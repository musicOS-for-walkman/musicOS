/* present_sdl.c - desktop (Linux/macOS) presenter for the musicOS player.
 *
 * Implements the player-facing subset of bootui/present.h with a single SDL2
 * window.  The device presenter streams BGRA pixels into an EGL fbdev surface
 * on the Mali GPU; here the same BGRA bytes go straight into an
 * SDL_PIXELFORMAT_ARGB8888 streaming texture (little-endian: B,G,R,A), so the
 * LVGL flush callback and main.c stay unchanged.
 *
 * Environment:
 *   MUSICOS_SCALE=2        UI render factor 1-2 (framebuffer and window; DPR=2)
 *   MUSICOS_WINDOW_SCALE=2 extra window multiplier 1-4 (default 1)
 *   MUSICOS_SHOT=out.bmp   save the first presented frame, then keep running
 */
#include "musicos_platform/present.h"
#include "../common/mp_log_internal.h"

#include <SDL2/SDL.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

double present_t_upload, present_t_draw, present_t_swap;
double present_t_swz, present_t_tex;

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static int g_w = 480, g_h = 800;
static int g_rotate;
static int g_bgra_mode = PRESENT_BGRA_AUTO;
static const char *g_shot;
static int g_shot_done;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int present_window_size(int *w, int *h) {
    if (!g_win) return -1;
    SDL_GetWindowSize(g_win, w, h);
    return 0;
}

/* Window coordinates -> 480x800 UI coordinates, honouring renderer logical
 * size/letterboxing.  Used by the SDL input layer. */
void present_window_to_ui(int wx, int wy, int *ux, int *uy) {
    if (g_ren) {
        float lx = (float)wx, ly = (float)wy;
        SDL_RenderWindowToLogical(g_ren, wx, wy, &lx, &ly);
        *ux = (int)lx;
        *uy = (int)ly;
    } else {
        int ww = g_w, wh = g_h;
        SDL_GetWindowSize(g_win, &ww, &wh);
        if (ww <= 0) ww = g_w;
        if (wh <= 0) wh = g_h;
        *ux = wx * g_w / ww;
        *uy = wy * g_h / wh;
    }
    if (*ux < 0) *ux = 0;
    if (*ux >= g_w) *ux = g_w - 1;
    if (*uy < 0) *uy = 0;
    if (*uy >= g_h) *uy = g_h - 1;
}

/* The compositor may clamp a 2x window (960x1600) to the usable screen
 * height, leaving a window whose aspect no longer matches the 480:800 UI.
 * SDL's logical-size viewport then extends past the drawable, so the bottom is
 * clipped and mouse coordinates are offset.  Shrink the window inside the
 * clamped size while keeping the UI aspect; logical-size scaling then fits the
 * whole frame and SDL_RenderWindowToLogical maps input correctly. */
static void fit_window_aspect(void) {
    if (!g_win) return;
    int ww = 0, wh = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;

    int nw = ww;
    int nh = (int)((long long)ww * g_h / g_w);
    if (nh > wh) {
        nh = wh;
        nw = (int)((long long)wh * g_w / g_h);
    }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw != ww || nh != wh) {
        SDL_SetWindowSize(g_win, nw, nh);
        SDL_SetWindowPosition(g_win, SDL_WINDOWPOS_CENTERED,
                              SDL_WINDOWPOS_CENTERED);
        SDL_PumpEvents();
        mp__log("present", "window fitted to %dx%d (UI %dx%d)\n",
                nw, nh, g_w, g_h);
    }
}

static int render_size(int *w, int *h) {
    if (!g_ren) return -1;
    if (SDL_GetRendererOutputSize(g_ren, w, h) != 0) return -1;
    return 0;
}

static void save_screenshot(void) {
    if (!g_shot || !g_shot[0] || g_shot_done) return;
    g_shot_done = 1;

    int w = 0, h = 0;
    if (render_size(&w, &h) != 0 || w <= 0 || h <= 0) {
        mp__log("present", "shot: no renderer size\n");
        return;
    }
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32,
                                                    SDL_PIXELFORMAT_ARGB8888);
    if (!s) return;
    if (SDL_RenderReadPixels(g_ren, NULL, SDL_PIXELFORMAT_ARGB8888,
                             s->pixels, s->pitch) == 0) {
        if (SDL_SaveBMP(s, g_shot) == 0)
            mp__log("present", "wrote %s (%dx%d)\n", g_shot, w, h);
        else
            mp__log("present", "SDL_SaveBMP %s: %s\n", g_shot, SDL_GetError());
    } else {
        mp__log("present", "read pixels: %s\n", SDL_GetError());
    }
    SDL_FreeSurface(s);
}

int present_init(int w, int h) {
    if (g_win) return 0;

    /* The caller passes design units; the framebuffer is design*scale. */
    {
        int factor = 1;
        const char *e = getenv("MUSICOS_SCALE");
        if (e && e[0]) factor = atoi(e);
        if (factor < 1) factor = 1;
        if (factor > 2) factor = 2;
        if (w > 0) w *= factor;
        if (h > 0) h *= factor;
    }
    if (w > 0) g_w = w;
    if (h > 0) g_h = h;

    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        mp__log("present", "SDL video init: %s\n", SDL_GetError());
        return -1;
    }

    /* Window multiplier, independent of the UI render factor: on wasm the
     * canvas should be exactly the UI framebuffer (960x1600 at 2x) and the
     * browser downsamples it into the photo's screen area. */
    int scale = 1;
    const char *s = getenv("MUSICOS_WINDOW_SCALE");
    if (s && s[0]) {
        scale = atoi(s);
        if (scale < 1) scale = 1;
        if (scale > 4) scale = 4;
    }

    g_win = SDL_CreateWindow("musicOS",
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             g_w * scale, g_h * scale,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!g_win) {
        mp__log("present", "SDL_CreateWindow: %s\n", SDL_GetError());
        return -1;
    }

    g_ren = SDL_CreateRenderer(g_win, -1,
                               SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren)
        g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) {
        mp__log("present", "SDL_CreateRenderer: %s\n", SDL_GetError());
        return -1;
    }
    fit_window_aspect();
    SDL_RenderSetLogicalSize(g_ren, g_w, g_h);

#ifdef MUSICOS_WASM
    /* The canvas backing store is the display's device-pixel size, which is
     * rarely an integer multiple of 480.  Nearest looks right only on exact
     * integer scales; anywhere else bilinear is the lesser evil. */
    {
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(g_ren, &ow, &oh);
        float ratio = ow > 0 ? (float)ow / (float)g_w : 1.0f;
        float rounded = SDL_roundf(ratio);
        int integer = SDL_fabsf(ratio - rounded) < 0.02f;
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, integer ? "0" : "1");
        mp__log("present", "canvas %dx%d -> ui %dx%d ratio %.3f (%s)\n",
                ow, oh, g_w, g_h, ratio, integer ? "nearest" : "linear");
    }
#endif

    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888,
                              SDL_TEXTUREACCESS_STREAMING, g_w, g_h);
    if (!g_tex) {
        mp__log("present", "SDL_CreateTexture: %s\n", SDL_GetError());
        return -1;
    }
    SDL_SetTextureBlendMode(g_tex, SDL_BLENDMODE_NONE);

    uint8_t *zero = (uint8_t *)calloc((size_t)g_w * g_h, 4);
    if (zero) {
        SDL_UpdateTexture(g_tex, NULL, zero, g_w * 4);
        free(zero);
    }
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_RenderPresent(g_ren);

    g_shot = getenv("MUSICOS_SHOT");
    return 0;
}

void present_frame(const void *pixels) {
    if (!g_tex || !pixels) return;
    double t0 = now_ms();
    SDL_UpdateTexture(g_tex, NULL, pixels, g_w * 4);
    present_t_upload = now_ms() - t0;
    present_t_swz = present_t_tex = 0;
    present_commit();
}

void present_upload_rect(const void *pixels, int x, int y, int w, int h) {
    present_upload_rect_pitch(pixels, w * 4, x, y, w, h);
}

void present_upload_rect_pitch(const void *pixels, int pitch, int x, int y,
                               int w, int h) {
    if (!g_tex || !pixels || w <= 0 || h <= 0) return;
    double t0 = now_ms();
    SDL_Rect r = { x, y, w, h };
    SDL_UpdateTexture(g_tex, &r, pixels, pitch);
    present_t_upload += now_ms() - t0;
}

void present_upload_rect_bgra(const void *pixels, int x, int y, int w, int h) {
    present_upload_rect_bgra_pitch(pixels, w * 4, x, y, w, h);
}

/* LVGL ARGB8888 in memory is B,G,R,A on little-endian hosts, which is exactly
 * what SDL_PIXELFORMAT_ARGB8888 expects, so no swizzle is needed. */
void present_upload_rect_bgra_pitch(const void *pixels, int pitch, int x, int y,
                                    int w, int h) {
    if (!g_tex || !pixels || w <= 0 || h <= 0) return;
    double t0 = now_ms();
    SDL_Rect r = { x, y, w, h };
    SDL_UpdateTexture(g_tex, &r, pixels, pitch);
    present_t_upload += now_ms() - t0;
    present_t_swz = present_t_tex = 0;
}

void present_commit(void) {
    if (!g_ren || !g_tex) return;
    double t0 = now_ms();
    SDL_RenderClear(g_ren);
    SDL_RenderCopy(g_ren, g_tex, NULL, NULL);
    SDL_RenderPresent(g_ren);
    present_t_swap = now_ms() - t0;
    present_t_draw = present_t_swap;
    save_screenshot();
}

void present_swap(void) {
    present_commit();
}

void present_close(void) {
    if (g_tex) { SDL_DestroyTexture(g_tex); g_tex = NULL; }
    if (g_ren) { SDL_DestroyRenderer(g_ren); g_ren = NULL; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = NULL; }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

/* The desktop build never writes mem; keep the window alive so a debug run is
 * not disturbed if the state machine ever asks for a suspend cycle. */
/* No EGL in the browser build: the GPU scenes are stubs and never run, but the
 * symbols must exist for a uniform scene list (P0-09). */
int present_gpu_available(void) { return 0; }
int present_gpu_begin(void) { return -1; }
/* No EGL here: there is no GPU frame to read back. */
int present_gpu_readback_bgra(void *dst, int w, int h) {
    (void)dst;
    (void)w;
    (void)h;
    return -1;
}
void present_gpu_end(void) { }
unsigned present_gpu_frames(void) { return 0; }
unsigned present_context_gen(void) { return 0; }

void present_suspend(void) {}
int present_reinit(void) { return 0; }
int present_resume(void) { return 0; }
int present_panel_off(void) { return 0; }
int present_panel_on(void) { return 0; }

void present_set_rotate(int r) { g_rotate = r; }
int present_get_rotate(void) { return g_rotate; }

void present_set_bgra_mode(int mode) { g_bgra_mode = mode; }
int present_get_bgra_mode(void) { return g_bgra_mode; }

const char *present_bgra_mode_name(int mode) {
    switch (mode) {
    case PRESENT_BGRA_CPU: return "cpu";
    case PRESENT_BGRA_DIRECT: return "direct";
    case PRESENT_BGRA_SHADER: return "shader";
    case PRESENT_BGRA_AUTO:
    default: return "auto";
    }
}

void present_reset_texture(void) {
    if (!g_tex) return;
    uint8_t *zero = (uint8_t *)calloc((size_t)g_w * g_h, 4);
    if (!zero) return;
    SDL_UpdateTexture(g_tex, NULL, zero, g_w * 4);
    free(zero);
    present_t_swz = present_t_tex = 0;
}

int present_readback_rgba(void *out, int w, int h) {
    if (!g_ren || !g_tex || !out || w <= 0 || h <= 0) return -1;

    /* Render into an off-screen target so the result is exactly w*h and is
     * unaffected by window scaling / letterboxing. */
    SDL_Texture *rt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_TARGET, w, h);
    if (!rt) return -1;
    uint8_t *tmp = (uint8_t *)malloc((size_t)w * h * 4);
    if (!tmp) { SDL_DestroyTexture(rt); return -1; }

    int rc = -1;
    if (SDL_SetRenderTarget(g_ren, rt) == 0) {
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
        SDL_RenderClear(g_ren);
        if (SDL_RenderCopy(g_ren, g_tex, NULL, NULL) == 0 &&
            SDL_RenderReadPixels(g_ren, NULL, SDL_PIXELFORMAT_ARGB8888,
                                 tmp, w * 4) == 0) {
            uint8_t *dst = (uint8_t *)out;
            /* GL convention used by the device test: row 0 is the bottom. */
            for (int y = 0; y < h; y++) {
                const uint8_t *row = tmp + (size_t)(h - 1 - y) * w * 4;
                for (int x = 0; x < w; x++) {
                    const uint8_t *p = row + (size_t)x * 4;
                    uint8_t *q = dst + ((size_t)y * w + x) * 4;
                    q[0] = p[2];
                    q[1] = p[1];
                    q[2] = p[0];
                    q[3] = p[3];
                }
            }
            rc = 0;
        }
        SDL_SetRenderTarget(g_ren, NULL);
    }

    free(tmp);
    SDL_DestroyTexture(rt);
    return rc;
}
