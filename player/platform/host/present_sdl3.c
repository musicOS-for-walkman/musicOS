/* present_sdl3.c - desktop (Linux/macOS) presenter for the musicOS player.
 *
 * Same job as present_sdl.c, but built against SDL3 so Wayland fractional
 * scaling works the way a HiDPI application should: the window is created in
 * logical units while the renderer gets a physical-pixel buffer.  At KDE 150%
 * a 2x (960x1600) UI therefore gets a 640x1067 logical window with a
 * 960x1600 pixel buffer instead of a 960x1600 logical window that the
 * compositor has to clamp and downscale.
 *
 * Environment:
 *   MUSICOS_SCALE=2        UI render factor 1-2 (framebuffer; DPR=2)
 *   MUSICOS_WINDOW_SCALE=2 extra physical window multiplier 1-4 (default 1)
 *   MUSICOS_SHOT=out.bmp   save the first presented frame, then keep running
 */
#include "musicos_platform/present.h"
#include "../common/mp_log_internal.h"

#include <SDL3/SDL.h>

/* Optional GLES2 backend.  The device presents through EGL fbdev and the GPU
 * scenes draw through GL; without this the desktop build could only ever show
 * the LVGL software path and the seven GPU scenes were no-op stubs, so every
 * scene bug had to be found on the device (2026-11-24 review MNT-05 ②).
 *
 * Enabled when a GL ES 2.0 context can be created; MUSICOS_HOST_GL=0 forces
 * the old SDL_Renderer path (useful on a box with no working ES driver). */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
/* GL_EXT_texture_format_BGRA8888 is an extension constant; gl2.h only carries
 * the core enums. */
#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif

#include <math.h>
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
static int g_w = 480, g_h = 800;   /* UI framebuffer, in physical pixels */
static int g_rotate;
static int g_bgra_mode = PRESENT_BGRA_AUTO;
static const char *g_shot;
static int g_shot_done;
/* MUSICOS_SHOT_FRAME=N: wait for the N-th presented frame before saving.  The
 * first frame of a --state run is often still the previous page, so a debug
 * screenshot of e.g. the playlist needs to wait. */
static unsigned g_shot_frame = 1;
static unsigned g_frame_no;

/* ---- optional GLES2 backend ---- */
static SDL_GLContext g_gl;
static int g_gl_mode;
static GLuint g_gl_prog, g_gl_tex, g_gl_vbo;
static GLint g_gl_a_pos = -1, g_gl_a_uv = -1, g_gl_u_tex = -1;
static unsigned g_ctx_gen;
static unsigned g_gpu_frames;
static int g_gl_w, g_gl_h;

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

/* Destination rect (in drawable pixels) that shows the g_w x g_h UI with its
 * aspect ratio preserved.  Used as the GL viewport so a scaled or HiDPI window
 * letterboxes instead of stretching, the same way the SDL_Renderer path does. */
static void gl_ui_viewport(int *vx, int *vy, int *vw, int *vh) {
    int dw = 0, dh = 0;
    SDL_GetWindowSizeInPixels(g_win, &dw, &dh);
    if (dw <= 0 || dh <= 0) { dw = g_w; dh = g_h; }
    long long lhs = (long long)dw * g_h;
    long long rhs = (long long)dh * g_w;
    if (lhs == rhs) {
        *vx = 0; *vy = 0; *vw = dw; *vh = dh;
        return;
    }
    if (lhs > rhs) {
        *vh = dh;
        *vw = (int)((long long)dh * g_w / g_h);
        *vx = (dw - *vw) / 2;
        *vy = 0;
    } else {
        *vw = dw;
        *vh = (int)((long long)dw * g_h / g_w);
        *vx = 0;
        *vy = (dh - *vh) / 2;
    }
}

/* Window coordinates -> UI pixel coordinates.  SDL3 accounts for both the
 * window's pixel density and the logical-presentation letterbox, so this is
 * correct at 1x, 2x and fractional desktop scales. */
void present_window_to_ui(int wx, int wy, int *ux, int *uy) {
    float x = 0, y = 0;
    if (g_ren) {
        SDL_RenderCoordinatesFromWindow(g_ren, (float)wx, (float)wy, &x, &y);
    } else if (g_gl_mode) {
        /* No renderer in GL mode: map through the window size and the
         * letterboxed viewport by hand (2026-11-26 review P1-05). */
        int ww = 0, wh = 0, dw = 0, dh = 0;
        int vx = 0, vy = 0, vw = g_w, vh = g_h;
        SDL_GetWindowSize(g_win, &ww, &wh);             /* logical points */
        SDL_GetWindowSizeInPixels(g_win, &dw, &dh);     /* drawable pixels */
        gl_ui_viewport(&vx, &vy, &vw, &vh);
        if (ww <= 0 || wh <= 0 || dw <= 0 || dh <= 0 || vw <= 0 || vh <= 0) {
            *ux = wx; *uy = wy;
            return;
        }
        /* Window point -> drawable pixel -> UI pixel.  Scaling by the viewport
         * size instead of the drawable size is only correct when there is no
         * letterbox and no HiDPI (2026-11-26 follow-up review F-04). */
        float px = (float)wx * (float)dw / (float)ww;
        float py = (float)wy * (float)dh / (float)wh;
        x = (px - (float)vx) * (float)g_w / (float)vw;
        y = (py - (float)vy) * (float)g_h / (float)vh;
    } else {
        *ux = wx;
        *uy = wy;
        return;
    }
    *ux = (int)x;
    *uy = (int)y;
    if (*ux < 0) *ux = 0;
    if (*ux >= g_w) *ux = g_w - 1;
    if (*uy < 0) *uy = 0;
    if (*uy >= g_h) *uy = g_h - 1;
}

static unsigned shot_frame_env(void) {
    const char *e = getenv("MUSICOS_SHOT_FRAME");
    long v = e && e[0] ? strtol(e, NULL, 10) : 1;
    if (v < 1) v = 1;
    return (unsigned)v;
}

/* ------------------------------------------------------------------ */
/* GLES2 backend                                                       */
/* ------------------------------------------------------------------ */

static const char *GL_VS =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

/* The UI framebuffer is BGRA in memory (LVGL ARGB8888 on little endian), so
 * the texture is uploaded as BGRA when the driver accepts GL_BGRA_EXT and
 * swizzled in the shader otherwise - the same decision the device presenter
 * makes (ADR-0012). */
static const char *GL_FS_RGBA =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = texture2D(u_tex, v_uv); }\n";

static const char *GL_FS_BGRA =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "  vec4 c = texture2D(u_tex, v_uv);\n"
    "  gl_FragColor = vec4(c.b, c.g, c.r, c.a);\n"
    "}\n";

static int g_gl_bgra_texture;

static GLuint compile(GLenum type, const char *src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        mp__log("present", "gl shader: %s\n", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static int gl_build_ui_pipeline(void) {
    GLuint vs = compile(GL_VERTEX_SHADER, GL_VS);
    GLuint fs = compile(GL_FRAGMENT_SHADER,
                        g_gl_bgra_texture ? GL_FS_RGBA : GL_FS_BGRA);
    if (!vs || !fs) return -1;
    g_gl_prog = glCreateProgram();
    glAttachShader(g_gl_prog, vs);
    glAttachShader(g_gl_prog, fs);
    glLinkProgram(g_gl_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(g_gl_prog, GL_LINK_STATUS, &ok);
    if (!ok) return -1;
    g_gl_a_pos = glGetAttribLocation(g_gl_prog, "a_pos");
    g_gl_a_uv = glGetAttribLocation(g_gl_prog, "a_uv");
    g_gl_u_tex = glGetUniformLocation(g_gl_prog, "u_tex");

    /* Full-screen triangle strip in clip space: pos.xy + uv.xy. */
    static const float quad[] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 0.0f,
    };
    glGenBuffers(1, &g_gl_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_gl_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);

    glGenTextures(1, &g_gl_tex);
    glBindTexture(GL_TEXTURE_2D, g_gl_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0,
                 g_gl_bgra_texture ? GL_BGRA_EXT : GL_RGBA,
                 g_gl_w, g_gl_h, 0,
                 g_gl_bgra_texture ? GL_BGRA_EXT : GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);
    return 0;
}

static void gl_draw_ui(void) {
    if (!g_gl_prog) return;
    int vx = 0, vy = 0, vw = g_gl_w, vh = g_gl_h;
    gl_ui_viewport(&vx, &vy, &vw, &vh);
    glViewport(vx, vy, vw, vh);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(g_gl_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_gl_tex);
    glUniform1i(g_gl_u_tex, 0);
    glBindBuffer(GL_ARRAY_BUFFER, g_gl_vbo);
    if (g_gl_a_pos >= 0) {
        glEnableVertexAttribArray((GLuint)g_gl_a_pos);
        glVertexAttribPointer((GLuint)g_gl_a_pos, 2, GL_FLOAT, GL_FALSE, 16,
                              (const void *)0);
    }
    if (g_gl_a_uv >= 0) {
        glEnableVertexAttribArray((GLuint)g_gl_a_uv);
        glVertexAttribPointer((GLuint)g_gl_a_uv, 2, GL_FLOAT, GL_FALSE, 16,
                              (const void *)(2 * sizeof(float)));
    }
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void gl_upload_rect(const void *pixels, int pitch, int x, int y,
                           int w, int h) {
    if (!pixels || w <= 0 || h <= 0) return;
    glBindTexture(GL_TEXTURE_2D, g_gl_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    GLenum fmt = g_gl_bgra_texture ? GL_BGRA_EXT : GL_RGBA;
    size_t row = (size_t)w * 4u;
    if (pitch == (int)row) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, fmt, GL_UNSIGNED_BYTE,
                        pixels);
        return;
    }
    /* GLES2 has no GL_UNPACK_ROW_LENGTH, so a source row that is wider than the
     * rectangle (LVGL repaints a single dirty band with the full-screen stride)
     * has to be repacked or every row lands at the wrong offset
     * (2026-11-26 review P1-05). */
    uint8_t *tmp = malloc(row * (size_t)h);
    if (!tmp) return;
    const uint8_t *src = pixels;
    for (int i = 0; i < h; i++)
        memcpy(tmp + (size_t)i * row, src + (size_t)i * (size_t)pitch, row);
    glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, fmt, GL_UNSIGNED_BYTE, tmp);
    free(tmp);
}

/* Try the ES2 context.  Returns 0 when it is usable. */
static int gl_try_init(void) {
    const char *e = getenv("MUSICOS_HOST_GL");
    if (e && e[0] == '0') return -1;
    if (g_gl) return 0;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    g_gl = SDL_GL_CreateContext(g_win);
    if (!g_gl) {
        mp__log("present", "GL ES2 unavailable (%s); software path\n",
              SDL_GetError());
        return -1;
    }
    SDL_GL_MakeCurrent(g_win, g_gl);

    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    g_gl_bgra_texture = ext && strstr(ext, "GL_EXT_texture_format_BGRA8888");
    g_gl_w = g_w;
    g_gl_h = g_h;
    if (gl_build_ui_pipeline() != 0) {
        mp__log("present", "GL pipeline build failed; software path\n");
        SDL_GL_DestroyContext(g_gl);
        g_gl = NULL;
        return -1;
    }
    g_ctx_gen++;
    mp__log("present", "GL ES2 backend: %s / %s (bgra_tex=%d)\n",
          glGetString(GL_VERSION), glGetString(GL_RENDERER),
          g_gl_bgra_texture);
    return 0;
}

static void save_screenshot(void) {
    if (!g_shot || !g_shot[0] || g_shot_done) return;
    if (++g_frame_no < g_shot_frame) return;
    g_shot_done = 1;

    SDL_Surface *s = NULL;
    if (g_gl_mode) {
        /* SDL_RenderReadPixels needs a renderer; the GL path has none, so read
         * the back buffer directly (before the swap, i.e. from the caller). */
        /* GL_RGBA gives R,G,B,A bytes; on little endian that is SDL's
         * ABGR8888 (declaring ARGB8888 produced red/blue swapped shots)
         * (2026-11-26 review P1-05). */
        s = SDL_CreateSurface(g_gl_w, g_gl_h, SDL_PIXELFORMAT_ABGR8888);
        if (s) {
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, g_gl_w, g_gl_h, GL_RGBA, GL_UNSIGNED_BYTE,
                         s->pixels);
            /* GL origin is bottom-left; SDL surfaces are top-down. */
            size_t stride = (size_t)g_gl_w * 4;
            uint8_t *tmp = malloc(stride);
            if (tmp) {
                uint8_t *px = (uint8_t *)s->pixels;
                for (int y = 0; y < g_gl_h / 2; y++) {
                    uint8_t *a = px + (size_t)y * stride;
                    uint8_t *b = px + (size_t)(g_gl_h - 1 - y) * stride;
                    memcpy(tmp, a, stride);
                    memcpy(a, b, stride);
                    memcpy(b, tmp, stride);
                }
                free(tmp);
            }
        }
    } else {
        s = SDL_RenderReadPixels(g_ren, NULL);
    }
    if (!s) {
        mp__log("present", "read pixels: %s\n", SDL_GetError());
        return;
    }
    if (SDL_SaveBMP(s, g_shot))
        mp__log("present", "wrote %s (%dx%d)\n", g_shot, s->w, s->h);
    else
        mp__log("present", "SDL_SaveBMP %s: %s\n", g_shot, SDL_GetError());
    SDL_DestroySurface(s);
}

/* Logical window size whose renderer buffer is target_px_w x target_px_h at
 * the current display density.  SDL3 reports the fractional Wayland scale
 * (1.5 on KDE 150%) through SDL_GetWindowPixelDensity(). */
static void size_window_for_pixels(int target_px_w, int target_px_h) {
    float density = SDL_GetWindowPixelDensity(g_win);
    if (density <= 0) density = 1;
    int lw = (int)ceilf((float)target_px_w / density);
    int lh = (int)ceilf((float)target_px_h / density);
    if (lw < 1) lw = 1;
    if (lh < 1) lh = 1;
    SDL_SetWindowSize(g_win, lw, lh);

    /* If the compositor still refuses the size, keep the UI aspect and let
     * logical presentation scale the frame into whatever is left. */
    int pw = 0, ph = 0, ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(g_win, &pw, &ph);
    SDL_GetWindowSize(g_win, &ww, &wh);
    if (ww > 0 && wh > 0 && pw > 0 && ph > 0) {
        long long lhs = (long long)pw * target_px_h;
        long long rhs = (long long)ph * target_px_w;
        if (lhs != rhs) {
            int nw = ww;
            int nh = (int)((long long)ww * g_h / g_w);
            if (nh > wh) {
                nh = wh;
                nw = (int)((long long)wh * g_w / g_h);
            }
            if (nw > 0 && nh > 0 && (nw != ww || nh != wh)) {
                SDL_SetWindowSize(g_win, nw, nh);
            }
        }
    }
    SDL_PumpEvents();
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

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        mp__log("present", "SDL video init: %s\n", SDL_GetError());
        return -1;
    }

    int win_scale = 1;
    const char *s = getenv("MUSICOS_WINDOW_SCALE");
    if (s && s[0]) {
        win_scale = atoi(s);
        if (win_scale < 1) win_scale = 1;
        if (win_scale > 4) win_scale = 4;
    }

    /* SDL_WINDOW_OPENGL is required before the context request; when no ES
     * driver exists the renderer path below still works (SDL3 tolerates the
     * flag for software renderers). */
    g_win = SDL_CreateWindow("musicOS", g_w * win_scale, g_h * win_scale,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                             SDL_WINDOW_OPENGL);
    if (!g_win) {
        mp__log("present", "SDL_CreateWindow: %s\n", SDL_GetError());
        return -1;
    }
    SDL_SetWindowPosition(g_win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    size_window_for_pixels(g_w * win_scale, g_h * win_scale);

    /* Prefer the GLES2 backend: it is the only path that can run the real GPU
     * scenes.  Falls back to the SDL_Renderer path when no ES driver answers. */
    if (gl_try_init() == 0) {
        g_gl_mode = 1;
        g_shot = getenv("MUSICOS_SHOT");
        g_shot_frame = shot_frame_env();
        return 0;
    }

    g_ren = SDL_CreateRenderer(g_win, NULL);
    if (!g_ren) {
        mp__log("present", "SDL_CreateRenderer: %s\n", SDL_GetError());
        return -1;
    }
    if (!SDL_SetRenderVSync(g_ren, 1)) {
        /* vsync is best-effort; software renderers reject it. */
    }

    /* The UI framebuffer is g_w x g_h; logical presentation handles the
     * 1-2 pixel letterbox when the logical size cannot be exactly divided. */
    if (!SDL_SetRenderLogicalPresentation(g_ren, g_w, g_h,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
        mp__log("present", "logical presentation: %s\n", SDL_GetError());
    }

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

    int ww = 0, wh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    SDL_GetWindowSizeInPixels(g_win, &pw, &ph);
    mp__log("present", "window %dx%d logical, %dx%d px, UI %dx%d\n",
            ww, wh, pw, ph, g_w, g_h);

    g_shot = getenv("MUSICOS_SHOT");
    g_shot_frame = shot_frame_env();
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
    if (g_gl_mode) {
        if (!pixels || w <= 0 || h <= 0) return;
        double t0 = now_ms();
        gl_upload_rect(pixels, pitch, x, y, w, h);
        present_t_upload += now_ms() - t0;
        present_t_swz = present_t_tex = 0;
        return;
    }
    if (!g_tex || !pixels || w <= 0 || h <= 0) return;
    double t0 = now_ms();
    SDL_Rect r = { x, y, w, h };
    SDL_UpdateTexture(g_tex, &r, pixels, pitch);
    present_t_upload += now_ms() - t0;
    present_t_swz = present_t_tex = 0;
}

void present_commit(void) {
    if (g_gl_mode) {
        double t0 = now_ms();
        gl_draw_ui();
        save_screenshot();
        SDL_GL_SwapWindow(g_win);
        present_t_swap = now_ms() - t0;
        present_t_draw = present_t_swap;
        return;
    }
    if (!g_ren || !g_tex) return;
    double t0 = now_ms();
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_tex, NULL, NULL);
    SDL_RenderPresent(g_ren);
    present_t_swap = now_ms() - t0;
    present_t_draw = present_t_swap;
    save_screenshot();
}

void present_swap(void) {
    present_commit();
}

void present_close(void) {
    if (g_gl_mode) {
        if (g_gl_tex) { glDeleteTextures(1, &g_gl_tex); g_gl_tex = 0; }
        if (g_gl_vbo) { glDeleteBuffers(1, &g_gl_vbo); g_gl_vbo = 0; }
        if (g_gl_prog) { glDeleteProgram(g_gl_prog); g_gl_prog = 0; }
        if (g_gl) { SDL_GL_DestroyContext(g_gl); g_gl = NULL; }
        g_gl_mode = 0;
    }
    if (g_tex) { SDL_DestroyTexture(g_tex); g_tex = NULL; }
    if (g_ren) { SDL_DestroyRenderer(g_ren); g_ren = NULL; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = NULL; }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

/* Raw GPU scene frame: the scene owns the whole surface, so the presenter only
 * makes the context current and swaps (present.h contract).  Without a GL
 * context the scenes cannot run and the caller keeps the LVGL path. */
int present_gpu_available(void) { return g_gl_mode ? 1 : 0; }

int present_gpu_begin(void) {
    if (!g_gl_mode || !g_gl) return -1;
    if (!SDL_GL_MakeCurrent(g_win, g_gl)) return -1;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    /* The scene draws in UI coordinates; the viewport maps them onto the
     * letterboxed drawable so a scaled window is not distorted (P1-05). */
    int vx = 0, vy = 0, vw = g_gl_w, vh = g_gl_h;
    gl_ui_viewport(&vx, &vy, &vw, &vh);
    glViewport(vx, vy, vw, vh);
    return 0;
}

void present_gpu_end(void) {
    if (!g_gl_mode || !g_gl) return;
    save_screenshot();
    SDL_GL_SwapWindow(g_win);
    g_gpu_frames++;
}

unsigned present_gpu_frames(void) { return g_gpu_frames; }

unsigned present_context_gen(void) { return g_ctx_gen; }

/* The desktop build never writes mem; keep the window alive so a debug run is
 * not disturbed if the state machine ever asks for a suspend cycle. */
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
    if (g_gl_mode) {
        /* GL mode has no SDL texture: clear the UI texture itself, or the
         * previous frame's pixels survive a reset and the untouched area of the
         * readback is stale (2026-11-26 review P1-05). */
        if (!g_gl_tex) return;
        size_t bytes = (size_t)g_gl_w * (size_t)g_gl_h * 4u;
        void *zero = calloc(1, bytes);
        if (!zero) return;
        glBindTexture(GL_TEXTURE_2D, g_gl_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_gl_w, g_gl_h,
                        g_gl_bgra_texture ? GL_BGRA_EXT : GL_RGBA,
                        GL_UNSIGNED_BYTE, zero);
        free(zero);
        present_t_swz = present_t_tex = 0;
        return;
    }
    if (!g_tex) return;
    uint8_t *zero = (uint8_t *)calloc((size_t)g_w * g_h, 4);
    if (!zero) return;
    SDL_UpdateTexture(g_tex, NULL, zero, g_w * 4);
    free(zero);
    present_t_swz = present_t_tex = 0;
}

/* Read the raw GPU scene surface back as top-down BGRA.  Called after a scene
 * frame, so the colours are the scene's own output, not the LVGL texture the
 * software path uploads.  The viewport must match w*h exactly: a letterboxed
 * or scaled window would otherwise hand a cropped/undersized frame to a
 * regression baseline that believes it is the 480x800 panel. */
int present_gpu_readback_bgra(void *dst, int w, int h) {
    if (!dst || w <= 0 || h <= 0) return -1;
    if (!g_gl_mode || !g_gl) return -1;
    if (!SDL_GL_MakeCurrent(g_win, g_gl)) return -1;
    int vx = 0, vy = 0, vw = g_gl_w, vh = g_gl_h;
    gl_ui_viewport(&vx, &vy, &vw, &vh);
    if (vw != w || vh != h) {
        mp__log("present", "gpu readback: viewport %dx%d != %dx%d\n",
              vw, vh, w, h);
        return -1;
    }
    size_t row = (size_t)w * 4u;
    unsigned char *tmp = malloc(row * (size_t)h);
    if (!tmp) return -1;
    glFinish();
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(vx, vy, vw, vh, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    if (glGetError() != 0) {
        free(tmp);
        return -1;
    }
    /* GL origin is bottom-left and the bytes are RGBA; display_fb() is
     * top-down BGRA, so flip the rows and swap R/B while copying. */
    unsigned char *out = dst;
    for (int y = 0; y < h; y++) {
        const unsigned char *src = tmp + (size_t)(h - 1 - y) * row;
        unsigned char *d = out + (size_t)y * row;
        for (int x = 0; x < w; x++) {
            d[0] = src[2];   /* B */
            d[1] = src[1];   /* G */
            d[2] = src[0];   /* R */
            d[3] = src[3];   /* A */
            src += 4;
            d += 4;
        }
    }
    free(tmp);
    return 0;
}

int present_readback_rgba(void *out, int w, int h) {
    if (!out || w <= 0 || h <= 0) return -1;
    if (g_gl_mode) {
        /* GL mode has no renderer: draw the UI texture offscreen and read the
         * pixels back.  Required by --present-selftest, which reported 0/3
         * modes on the desktop (2026-11-26 review P1-05). */
        if (!g_gl_prog || !g_gl_tex) return -1;
        GLuint fbo = 0, tex = 0;
        glGenFramebuffers(1, &fbo);
        glGenTextures(1, &tex);
        if (!fbo || !tex) {
            if (fbo) glDeleteFramebuffers(1, &fbo);
            if (tex) glDeleteTextures(1, &tex);
            return -1;
        }
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, tex, 0);
        int rc = -1;
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
            GL_FRAMEBUFFER_COMPLETE) {
            glViewport(0, 0, w, h);
            glDisable(GL_SCISSOR_TEST);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glUseProgram(g_gl_prog);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, g_gl_tex);
            glUniform1i(g_gl_u_tex, 0);
            glBindBuffer(GL_ARRAY_BUFFER, g_gl_vbo);
            if (g_gl_a_pos >= 0) {
                glEnableVertexAttribArray((GLuint)g_gl_a_pos);
                glVertexAttribPointer((GLuint)g_gl_a_pos, 2, GL_FLOAT,
                                      GL_FALSE, 16, (const void *)0);
            }
            if (g_gl_a_uv >= 0) {
                glEnableVertexAttribArray((GLuint)g_gl_a_uv);
                glVertexAttribPointer((GLuint)g_gl_a_uv, 2, GL_FLOAT,
                                      GL_FALSE, 16,
                                      (const void *)(2 * sizeof(float)));
            }
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            /* GL row 0 is the bottom row; the device test expects that. */
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
            rc = (glGetError() == 0) ? 0 : -1;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        return rc;
    }
    if (!g_ren || !g_tex) return -1;

    SDL_Texture *rt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_TARGET, w, h);
    if (!rt) return -1;

    int rc = -1;
    if (SDL_SetRenderTarget(g_ren, rt)) {
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
        SDL_RenderClear(g_ren);
        if (SDL_RenderTexture(g_ren, g_tex, NULL, NULL)) {
            SDL_Surface *s = SDL_RenderReadPixels(g_ren, NULL);
            if (s) {
                SDL_Surface *argb = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888);
                if (argb) {
                    uint8_t *dst = (uint8_t *)out;
                    /* GL convention used by the device test: row 0 is bottom. */
                    for (int y = 0; y < h; y++) {
                        const uint8_t *row = (const uint8_t *)argb->pixels +
                                             (size_t)(h - 1 - y) * argb->pitch;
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
                    SDL_DestroySurface(argb);
                }
                SDL_DestroySurface(s);
            }
        }
        SDL_SetRenderTarget(g_ren, NULL);
    }

    SDL_DestroyTexture(rt);
    return rc;
}
