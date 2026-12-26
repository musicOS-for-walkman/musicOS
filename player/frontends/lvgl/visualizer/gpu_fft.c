/* visualizer/gpu_fft.c - GPU-rendered FFT view.
 *
 * The LVGL canvas path rasterises 480x800 on the CPU, blends it into the
 * display buffer and uploads it every frame (~36 ms of CPU at 20 fps).  This
 * module hands the frame to the GPU instead: the background, grid, bars and
 * peak caps are ~140 small draws, and the text is rendered by LVGL into the
 * (hidden) canvas once per change, uploaded as a texture and composited in
 * three regions.  LVGL keeps the full-screen object for the double-tap.
 *
 * The caller owns the surface via display_set_gpu_render(1); this module only
 * draws between present_gpu_begin()/present_gpu_end().
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "frontends/lvgl/ui/ui_audio.h"
#include "shared/i18n.h"
#include "shared/log.h"


#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/ui/gl_common.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "musicos_platform/present.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef void *EGLDisplay_;
#include "frontends/lvgl/ui/gl_es2.h"

#define SCR_W (UI_SCREEN_W * ui_scale())
#define SCR_H (UI_SCREEN_H * ui_scale())
#define FFT_X ui_sz(48)
#define FFT_Y ui_sz(90)
#define FFT_W ui_sz(404)
#define FFT_H ui_sz(VIS_FFT_H)
#define FFT_BOTTOM (FFT_Y + FFT_H)

typedef struct {
    unsigned prog;
    int a_pos, u_mvp, u_color;
} Solid;

typedef struct {
    unsigned prog;
    int a_pos, a_uv, u_mvp, u_tex, u_uvr;
} Tex;

static Solid g_solid;
static Tex g_tex;
static unsigned g_bg_prog;
static int g_bg_mvp;
static int g_bg_top = -1, g_bg_bot = -1;
static unsigned g_quad_vbo;
static unsigned g_overlay_tex;

/* The FFT needs a 8192-sample window; the tap/demo only delivers a frame's
 * worth of new samples.  Keep the window here and feed it whole. */
#define HIST_FRAMES 8192
static int16_t g_hist[HIST_FRAMES * 2];
static int g_hist_fill;

static void hist_append(const int16_t *pcm, int frames, int channels)
{
    if (frames <= 0 || !pcm) return;
    if (frames > HIST_FRAMES) {
        pcm += (frames - HIST_FRAMES) * channels;
        frames = HIST_FRAMES;
        g_hist_fill = 0;
    }
    if (g_hist_fill + frames > HIST_FRAMES) {
        int drop = g_hist_fill + frames - HIST_FRAMES;
        memmove(g_hist, g_hist + drop * 2,
                (size_t)(g_hist_fill - drop) * 2 * sizeof(int16_t));
        g_hist_fill -= drop;
    }
    if (channels == 1) {
        for (int i = 0; i < frames; i++) {
            g_hist[(g_hist_fill + i) * 2 + 0] = pcm[i];
            g_hist[(g_hist_fill + i) * 2 + 1] = pcm[i];
        }
    } else {
        memcpy(g_hist + g_hist_fill * 2, pcm,
               (size_t)frames * 2 * sizeof(int16_t));
    }
    g_hist_fill += frames;
}

static int g_ready;
static unsigned g_ctx_gen;
static double g_last_draw;
static double g_last_text;
static char g_text_mode[64];
static char g_text_stat[96];
static char g_text_title[128];
static char g_text_artist[128];
static int g_text_elapsed = -1, g_text_duration = -1;
/* Overlay texture = the LVGL canvas in physical pixels (filled in init). */
static int g_tex_w = UI_SCREEN_W, g_tex_h = UI_SCREEN_H;

static void gl_check(const char *what)
{
    unsigned e = 0;
    while ((e = glGetError()) != 0) LOG_D("vis-gpu", "GL 0x%x at %s\n", e, what);
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static const char *VS =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "varying vec2 v_uv;\n"
    "void main() { v_uv = a_uv; gl_Position = u_mvp * vec4(a_pos, 0.0, 1.0); }\n";

static const char *FS_SOLID =
    "precision mediump float;\n"
    "uniform vec4 u_color;\n"
    "void main() { gl_FragColor = u_color; }\n";

static const char *FS_BG =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform vec3 u_top;\n"
    "uniform vec3 u_bot;\n"
    "void main() {\n"
    "    gl_FragColor = vec4(mix(u_top, u_bot, v_uv.y), 1.0);\n"
    "}\n";

/* Overlay pixels are BGRA (LVGL canvas).  LVGL stores a transparent pixel as
 * "source colour + coverage alpha" (it short-circuits when dest alpha is 0), so
 * the texture is straight alpha: swap BGRA and blend with SRC_ALPHA.  Using
 * ONE / ONE_MINUS here kept glyph edges at full colour and flattened the
 * antialiasing. */
static const char *FS_TEX =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec4 u_uvr;\n"
    "void main() {\n"
    "    vec4 t = texture2D(u_tex, u_uvr.xy + v_uv * u_uvr.zw);\n"
    "    if (t.a < 0.004) discard;\n"
    "    gl_FragColor = vec4(t.bgr, t.a);\n"
    "}\n";

static void rgb(uint32_t c, float out[4])
{
    out[0] = ((c >> 16) & 255) / 255.0f;
    out[1] = ((c >> 8) & 255) / 255.0f;
    out[2] = (c & 255) / 255.0f;
    out[3] = 1.0f;
}

static void solid_quad(float x, float y, float w, float h, uint32_t color, int blend)
{
    if (blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    float m[16], c[4];
    gl_common_ortho_rect(m, x, y, w, h, SCR_W, SCR_H);
    rgb(color, c);
    glUseProgram(g_solid.prog);
    glUniformMatrix4fv(g_solid.u_mvp, 1, 0, m);
    glUniform4f(g_solid.u_color, c[0], c[1], c[2], 1.0f);
    glBindBuffer(GL_ARRAY_BUFFER, g_quad_vbo);
    glEnableVertexAttribArray((unsigned)g_solid.a_pos);
    glVertexAttribPointer((unsigned)g_solid.a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void tex_region(float x, float y, float w, float h)
{
    float m[16];
    gl_common_ortho_rect(m, x, y, w, h, SCR_W, SCR_H);
    glUseProgram(g_tex.prog);
    glUniformMatrix4fv(g_tex.u_mvp, 1, 0, m);
    glUniform1i(g_tex.u_tex, 0);
    glUniform4f(g_tex.u_uvr, x / g_tex_w, y / g_tex_h, w / g_tex_w, h / g_tex_h);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_overlay_tex);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindBuffer(GL_ARRAY_BUFFER, g_quad_vbo);
    glEnableVertexAttribArray((unsigned)g_tex.a_pos);
    glVertexAttribPointer((unsigned)g_tex.a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)g_tex.a_uv);
    glVertexAttribPointer((unsigned)g_tex.a_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* ---- text overlay --------------------------------------------------- */

static void draw_progress(VisCanvas *c, int elapsed, int duration)
{
    vis_canvas_fill_rect(c, 28, VIS_FOOTER_BAR_Y, 424, 3, 0x2a2a30);
    if (duration > 0 && elapsed > 0) {
        int w = (int)((int64_t)elapsed * 424 / duration);
        if (w > 424) w = 424;
        vis_canvas_fill_rect(c, 28, VIS_FOOTER_BAR_Y, w, 3, vis_rgb(C_ACCENT));
    }
}

static void overlay_build(Visualizer *v, const char *mode, const char *stat)
{
    VisCanvas *c = &v->canvas;
    if (!c->data) return;
    memset(c->data, 0, (size_t)c->stride * (size_t)c->h);

    VisText t;
    vis_text_begin(c, &t);
    vis_text_draw(&t, v->fonts->text_sm, vis_rgb(C_DIM), 28, 20, 300, mode,
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&t, v->fonts->text_xs, vis_rgb(C_MUTED), 250, 24, 202, stat,
                  LV_TEXT_ALIGN_RIGHT);

    static const double hz[4] = { 30.0, 100.0, 1000.0, 10000.0 };
    static const char *const names[4] = { "30", "100", "1k", "10k" };
    for (int i = 0; i < 4; i++) {
        int x = FFT_X + (int)(log(hz[i] / VIS_FMIN) / log(VIS_FMAX / VIS_FMIN) * FFT_W);
        if (x < FFT_X) x = FFT_X;
        if (x > FFT_X + FFT_W) x = FFT_X + FFT_W;
        vis_text_draw(&t, v->fonts->text_xs, vis_rgb(C_DIM), x - 20, VIS_FFT_LABEL_Y, 40,
                      names[i], LV_TEXT_ALIGN_CENTER);
    }
    static const char *const db_names[4] = { "0", "-20", "-40", "-60" };
    for (int i = 0; i < 4; i++) {
        int y = FFT_Y + (int)((double)i / 3.0 * FFT_H) - 9;
        vis_text_draw(&t, v->fonts->text_xs, vis_rgb(C_DIM), 0, y, 42, db_names[i],
                      LV_TEXT_ALIGN_RIGHT);
    }

    vis_text_draw(&t, v->fonts->text_lg, vis_rgb(C_STRONG), 28, VIS_FOOTER_TITLE_Y, 424,
                  v->info.title[0] ? v->info.title : TR(STR_VIS_NOT_PLAYING), LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&t, v->fonts->text_sm, vis_rgb(C_DIM), 28, VIS_FOOTER_ARTIST_Y, 424,
                  v->info.artist[0] ? v->info.artist : "—", LV_TEXT_ALIGN_LEFT);

    char el[24], du[24];
    int es = v->info.elapsed > 0 ? v->info.elapsed : 0;
    int ds = v->info.duration > 0 ? v->info.duration : 0;
    snprintf(el, sizeof el, "%d:%02d", es / 60, es % 60);
    snprintf(du, sizeof du, "%d:%02d", ds / 60, ds % 60);
    vis_text_draw(&t, v->fonts->text_xs, vis_rgb(C_DIM), 28, VIS_FOOTER_TIME_Y, 100, el,
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&t, v->fonts->text_xs, vis_rgb(C_DIM), 250, VIS_FOOTER_TIME_Y, 202, du,
                  LV_TEXT_ALIGN_RIGHT);
    vis_text_draw(&t, v->fonts->text_xs, vis_rgb(C_DIM), 250, VIS_FOOTER_HINT_Y, 202,
                  TR(STR_VIS_EXIT_HINT), LV_TEXT_ALIGN_RIGHT);
    vis_text_end(&t);

    draw_progress(c, es, ds);

    /* GLES2 has no GL_UNPACK_ROW_LENGTH: a canvas row that is padded has to be
     * repacked, otherwise the text is sheared (2026-11-26 report). */
    size_t row = (size_t)g_tex_w * 4u;
    if ((size_t)c->stride == row) {
        gl_common_upload_rgba(&g_overlay_tex, &g_tex_w, &g_tex_h, g_tex_w,
                              g_tex_h, c->data, 1);
    } else {
        glBindTexture(GL_TEXTURE_2D, g_overlay_tex);
        uint8_t *packed = malloc(row * (size_t)g_tex_h);
        if (packed) {
            for (int y = 0; y < g_tex_h; y++)
                memcpy(packed + (size_t)y * row,
                       c->data + (size_t)y * (size_t)c->stride, row);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_tex_w, g_tex_h, GL_RGBA,
                            GL_UNSIGNED_BYTE, packed);
            free(packed);
        }
    }
    gl_check("overlay upload");

    snprintf(g_text_mode, sizeof g_text_mode, "%s", mode);
    snprintf(g_text_stat, sizeof g_text_stat, "%s", stat);
    snprintf(g_text_title, sizeof g_text_title, "%s", v->info.title);
    snprintf(g_text_artist, sizeof g_text_artist, "%s", v->info.artist);
    g_text_elapsed = es;
    g_text_duration = ds;
    g_last_text = 0;
}

int vis_gpu_fft_init(Visualizer *v)
{
    if (g_ready) {
        /* Another scene may have rebound overlay_tex while it owned the
         * surface; re-take it before we draw (P0-06). */
        overlay_tex_bind_gl(g_tex.prog, g_quad_vbo, g_tex.a_pos, g_tex.a_uv,
                            g_tex.u_mvp, g_tex.u_tex, g_tex.u_uvr);
        return 0;
    }
    if (!v) return -1;
    if (present_gpu_begin() != 0) return -1;
    while (glGetError() != 0) { }
    /* The overlay is the LVGL canvas: physical size, physical stride. */
    g_tex_w = v->canvas.pw > 0 ? v->canvas.pw : SCR_W;
    g_tex_h = v->canvas.ph > 0 ? v->canvas.ph : SCR_H;

    g_solid.prog = gl_common_link_program(VS, FS_SOLID, "vis-gpu solid");
    g_tex.prog = gl_common_link_program(VS, FS_TEX, "vis-gpu tex");
    g_bg_prog = gl_common_link_program(VS, FS_BG, "vis-gpu bg");
    if (!g_solid.prog || !g_tex.prog || !g_bg_prog) return -1;

    g_solid.a_pos = glGetAttribLocation(g_solid.prog, "a_pos");
    g_solid.u_mvp = glGetUniformLocation(g_solid.prog, "u_mvp");
    g_solid.u_color = glGetUniformLocation(g_solid.prog, "u_color");
    g_tex.a_pos = glGetAttribLocation(g_tex.prog, "a_pos");
    g_tex.a_uv = glGetAttribLocation(g_tex.prog, "a_uv");
    g_tex.u_mvp = glGetUniformLocation(g_tex.prog, "u_mvp");
    g_tex.u_tex = glGetUniformLocation(g_tex.prog, "u_tex");
    g_tex.u_uvr = glGetUniformLocation(g_tex.prog, "u_uvr");
    g_bg_mvp = glGetUniformLocation(g_bg_prog, "u_mvp");
    g_bg_top = glGetUniformLocation(g_bg_prog, "u_top");
    g_bg_bot = glGetUniformLocation(g_bg_prog, "u_bot");

    g_quad_vbo = gl_common_create_unit_quad_vbo();
    if (!g_quad_vbo) return -1;

    /* Allocate-only: the canvas fills it on the first text refresh. */
    gl_common_upload_rgba(&g_overlay_tex, &g_tex_w, &g_tex_h, g_tex_w, g_tex_h,
                          NULL, 1);

    if (glGetError() != 0) {
        LOG_D("vis-gpu", "overlay texture alloc failed\n");
        if (g_overlay_tex) glDeleteTextures(1, &g_overlay_tex);
        g_overlay_tex = 0;
        return -1;
    }
    /* Hand the floating-layer compositor our program and quad: without this the
     * volume popup / toast over the fullscreen visualizer had no valid VBO
     * (2026-11-26 review P0-06). */
    overlay_tex_bind_gl(g_tex.prog, g_quad_vbo, g_tex.a_pos, g_tex.a_uv,
                        g_tex.u_mvp, g_tex.u_tex, g_tex.u_uvr);
    g_ready = 1;
    g_ctx_gen = present_context_gen();
    g_last_draw = 0;
    g_last_text = 0;
    overlay_build(v, TR(STR_VIS_MODE_FFT), "—");
    LOG_D("vis-gpu", "FFT scene ready (%dx%d overlay)\n", g_tex_w, g_tex_h);
    return 0;
}

void vis_gpu_fft_shutdown(Visualizer *v)
{
    (void)v;
    /* Keep the programs/texture: deleting and re-creating a 1.5 MB texture
     * between scenes made the next LVGL upload fail with GL_OUT_OF_MEMORY on
     * this driver.  The resources are small and stay for the process. */
    if (present_gpu_begin() == 0) {
        glFinish();
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        /* Let the next scene supply its own program/VBO instead of drawing
         * with ours (P0-06). */
        overlay_tex_release_gl();
    }
}

static uint32_t lerp_color(uint32_t a, uint32_t b, double t)
{
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    int r = (int)(ar + (br - ar) * t);
    int g = (int)(ag + (bg - ag) * t);
    int bl = (int)(ab + (bb - ab) * t);
    return (uint32_t)((r << 16) | (g << 8) | bl);
}

static void text_refresh(Visualizer *v, const char *mode, const char *stat)
{
    if (!strcmp(mode, g_text_mode) && !strcmp(stat, g_text_stat) &&
        !strcmp(v->info.title, g_text_title) &&
        !strcmp(v->info.artist, g_text_artist) &&
        v->info.elapsed == g_text_elapsed &&
        v->info.duration == g_text_duration)
        return;
    overlay_build(v, mode, stat);
}

int vis_gpu_fft_frame(Visualizer *v, double now)
{

    if (!v || !g_ready) return 0;
    if (present_context_gen() != g_ctx_gen) {
        /* suspend/resume recreated the context: our objects are gone, and the
         * compositor still holds the old texture ids (P1-03). */
        overlay_tex_forget_gl();
        g_ready = 0;
        if (vis_gpu_fft_init(v) != 0) return 0;
    }
    if (display_is_paused()) return 0;
    /* Throttle before touching the FFT: the app loop calls this every few
     * milliseconds, and an 8k FFT per call would saturate the CPU.  Honour
     * the "high-performance visualizer" option instead of always running at
     * 60 Hz; 33 ms is the same 30 fps cap as the software path. */
    double period = v->options.high_fps ? 16.0 : 33.0;
    if (now - g_last_draw < period) return 0;
    g_last_draw = now;

    int frames = 0;
    int rate = v->last_rate > 0 ? v->last_rate : 44100;
    int channels = 2;
    if (v->demo) {
        int want = rate / 60;
        if (want > VIS_PCM_FRAMES) want = VIS_PCM_FRAMES;
        v->demo_ms += 16;
        frames = vis_demo_pcm(v, v->pcm, want, rate);
    } else if (v->info.playing) {
        int r = 0, ch = 0;
        frames = ui_audio_tap_read(v->pcm, VIS_PCM_FRAMES, &r, &ch);
        if (r > 0) rate = r;
        if (ch > 0) channels = ch;
    }
    hist_append(v->pcm, frames, channels);
    vis_spectrum_set_rate(&v->spectrum, rate);
    vis_spectrum_process(&v->spectrum, g_hist, HIST_FRAMES, 2);

    char stat[96];
    if (!v->info.playing) {
        snprintf(stat, sizeof stat, "%s", TR(STR_VIS_PAUSED_SILENT));
    } else if (vis_spectrum_peak_hz(&v->spectrum) > 1.0) {
        snprintf(stat, sizeof stat, TR(STR_VIS_PEAK_FMT),
                 (int)lround(vis_spectrum_peak_hz(&v->spectrum)),
                 (int)lround(vis_spectrum_peak_db(&v->spectrum)));
    } else {
        snprintf(stat, sizeof stat, "— · %d dB",
                 (int)lround(vis_spectrum_level_db(&v->spectrum)));
    }
    char mode[64];
    if (rate % 1000 == 0)
        snprintf(mode, sizeof mode, TR(STR_VIS_FFT_MODE_INT_FMT), VIS_FFT_BANDS, rate / 1000);
    else
        snprintf(mode, sizeof mode, TR(STR_VIS_FFT_MODE_FLT_FMT), VIS_FFT_BANDS, rate / 1000.0);

    /* Text is cheap to rebuild but the full-screen upload is not; 5 Hz. */
    if (now - g_last_text > 200.0) {
        text_refresh(v, mode, stat);
        g_last_text = now;
    }

    if (!gl_common_frame_begin()) return 0;
    glViewport(0, 0, SCR_W, SCR_H);
    glDisable(0x0B71); /* GL_DEPTH_TEST */
    {
        /* Clear to the page colour: the gradient quad covers the screen, but a
         * partial upload or a scissored clear must not flash black. */
        uint32_t bg = C_BG_RGB;
        glClearColor((float)((bg >> 16) & 0xff) / 255.0f,
                     (float)((bg >> 8) & 0xff) / 255.0f,
                     (float)(bg & 0xff) / 255.0f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT);

    /* background gradient */
    float o[16];
    gl_common_ortho_rect(o, 0.0f, 0.0f, (float)SCR_W, (float)SCR_H, SCR_W,
                         SCR_H);
    glUseProgram(g_bg_prog);
    glUniformMatrix4fv(g_bg_mvp, 1, 0, o);
    /* Palette backdrop (light theme has a paper page, not a black one). */
    uint32_t top = C_ELEV_RGB, bot = C_BG_RGB;
    if (g_bg_top >= 0)
        glUniform3f(g_bg_top, (float)((top >> 16) & 0xff) / 255.0f,
                    (float)((top >> 8) & 0xff) / 255.0f,
                    (float)(top & 0xff) / 255.0f);
    if (g_bg_bot >= 0)
        glUniform3f(g_bg_bot, (float)((bot >> 16) & 0xff) / 255.0f,
                    (float)((bot >> 8) & 0xff) / 255.0f,
                    (float)(bot & 0xff) / 255.0f);
    glBindBuffer(GL_ARRAY_BUFFER, g_quad_vbo);
    glEnableVertexAttribArray((unsigned)g_tex.a_pos);
    glVertexAttribPointer((unsigned)g_tex.a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)g_tex.a_uv);
    glVertexAttribPointer((unsigned)g_tex.a_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
    glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    /* grid */
    for (int i = 0; i <= 6; i++) {
        int y = FFT_Y + FFT_H * i / 6;
        uint32_t line = (i == 0 || i == 6) ? C_LINE_RGB : C_LINE_SOFT_RGB;
        solid_quad((float)FFT_X, (float)y, (float)FFT_W, 1.0f, line, 0);
    }
    const double vlines[3] = { 100.0, 1000.0, 10000.0 };
    for (int i = 0; i < 3; i++) {
        int x = FFT_X + (int)(log(vlines[i] / VIS_FMIN) / log(VIS_FMAX / VIS_FMIN) * FFT_W);
        solid_quad((float)x, (float)FFT_Y, 1.0f, (float)FFT_H, C_LINE_SOFT_RGB, 0);
    }
    solid_quad((float)FFT_X, (float)FFT_Y, 1.0f, (float)FFT_H, C_LINE_RGB, 0);
    solid_quad((float)(FFT_X + FFT_W), (float)FFT_Y, 1.0f, (float)FFT_H,
               C_LINE_RGB, 0);
    solid_quad((float)FFT_X, (float)FFT_BOTTOM, (float)FFT_W, 1.0f,
               C_DIM_RGB, 0);

    /* bars + peak caps */
    uint32_t accent = vis_rgb(C_ACCENT);
    uint32_t aqua = vis_rgb(C_SCOPE_R);
    for (int i = 0; i < VIS_FFT_BANDS; i++) {
        int x = FFT_X + VIS_FFT_X0 + i * (VIS_BAR_W + VIS_BAR_GAP);
        int bw = VIS_BAR_W;
        double db = vis_spectrum_band_db(&v->spectrum, i);
        double frac = vis_db_frac(db);
        int h = (int)(frac * FFT_H);
        if (h < 1) continue;
        double t = (double)i / (VIS_FFT_BANDS - 1);
        uint32_t col = lerp_color(accent, aqua, t);
        col = lerp_color(0x2a2118, col, 0.55 + 0.45 * frac);
        solid_quad((float)x, (float)(FFT_BOTTOM - h), (float)bw, (float)h, col, 0);

        double pdb = vis_spectrum_band_peak_db(&v->spectrum, i);
        if (pdb > -59.0) {
            int py = FFT_BOTTOM - (int)(vis_db_frac(pdb) * FFT_H) - 2;
            if (py < FFT_Y) py = FFT_Y;
            solid_quad((float)x, (float)py, (float)bw, 2.0f, vis_rgb(C_STRONG), 0);
        }
    }

    /* text overlay: header, left axis, bottom + footer */
    tex_region(0, 0, SCR_W, ui_sz(90));
    tex_region(0, ui_sz(90), ui_sz(48), FFT_H + ui_sz(20));
    tex_region(0, FFT_BOTTOM + ui_sz(10), SCR_W,
               UI_SCREEN_H - (FFT_BOTTOM + 10));

    /* Floating LVGL layers (volume popup, toasts) sit above every scene; the
     * FFT only drew its own text regions, so they were invisible on top of the
     * fullscreen visualizer (2026-11-24 review GPU-02).  The envelope now owns
     * that step for every scene. */
    gl_common_frame_end(now);
    gl_check("frame");
    return 1;
}
