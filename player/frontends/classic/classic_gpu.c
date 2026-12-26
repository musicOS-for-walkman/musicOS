// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_gpu.c - Mali-450 / desktop GLES2 hardware compositor.
 *
 * Keeps the static metallic casing + Click Wheel resident in GPU memory
 * (`tex_body`, uploaded once per theme/context), double-buffers the LCD
 * viewport (`tex_lcd[2]`) for zero-copy 60 fps horizontal slide transitions,
 * and renders Click Wheel press / spin-glow effects via a fragment shader.
 */
#include "classic_gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "classic_coverflow.h"
#include "classic_gl_es2.h"
#include "classic_library.h"
#include "classic_render.h"
#include "musicos_platform/present.h"

#define GPU_ANIM_DUR_MS       180u
#define SHOWCASE_FADE_MS      800u
#define SHOWCASE_SLIDE_MS    5000u

struct ClassicGpu {
    unsigned ctx_gen;
    bool     ready;
    bool     has_bgra;

    unsigned vbo;
    unsigned prog_tex;
    int      tex_a_pos;
    int      tex_u_rect;
    int      tex_u_uv;
    int      tex_u_sam;
    int      tex_u_swap;
    int      tex_u_alpha;

    unsigned prog_fx;
    int      fx_a_pos;
    int      fx_u_rect;
    int      fx_u_col;
    int      fx_u_soft;

    unsigned tex_body;
    unsigned tex_lcd[2];
    unsigned tex_shadow;
    int      lcd_cur;
    bool     lcd_has_prev;
    ClassicCoverFlow *cf;
};

static const char *const k_tex_vs =
    "attribute vec2 a_pos;\n"
    "uniform vec4 u_rect;\n"
    "uniform vec4 u_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  vec2 p = u_rect.xy + a_pos * u_rect.zw;\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "  v_uv = u_uv.xy + a_pos * u_uv.zw;\n"
    "}\n";

static const char *const k_tex_fs =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform int u_swap;\n"
    "uniform float u_alpha;\n"
    "void main() {\n"
    "  vec4 c = texture2D(u_tex, v_uv);\n"
    "  vec3 rgb = (u_swap != 0) ? c.bgr : c.rgb;\n"
    "  gl_FragColor = vec4(rgb, c.a * u_alpha);\n"
    "}\n";

static const char *const k_fx_vs =
    "attribute vec2 a_pos;\n"
    "uniform vec4 u_rect;\n"
    "varying vec2 v_local;\n"
    "void main() {\n"
    "  vec2 p = u_rect.xy + a_pos * u_rect.zw;\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "  v_local = a_pos * 2.0 - 1.0;\n"
    "}\n";

static const char *const k_fx_fs =
    "precision mediump float;\n"
    "varying vec2 v_local;\n"
    "uniform vec4 u_col;\n"
    "uniform float u_soft;\n"
    "void main() {\n"
    "  float d = length(v_local);\n"
    "  float a = smoothstep(1.0, 1.0 - u_soft, d);\n"
    "  gl_FragColor = vec4(u_col.rgb, u_col.a * a);\n"
    "}\n";

static unsigned compile_sh(unsigned type, const char *src) {
    unsigned s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    int ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static unsigned link_prog(const char *vs_src, const char *fs_src) {
    unsigned vs = compile_sh(GL_VERTEX_SHADER, vs_src);
    unsigned fs = compile_sh(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    unsigned p = glCreateProgram();
    if (!p) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    int ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static unsigned alloc_tex(int w, int h, bool has_bgra) {
    unsigned t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    unsigned fmt = has_bgra ? GL_BGRA_EXT : GL_RGBA;
    glTexImage2D(GL_TEXTURE_2D, 0, (int)fmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, NULL);
    return t;
}

static void release_gl(ClassicGpu *g) {
    if (!g->ready) return;
    if (g->cf) classic_cf_release_gl(g->cf);
    if (g->prog_tex) glDeleteProgram(g->prog_tex);
    if (g->prog_fx)  glDeleteProgram(g->prog_fx);
    if (g->vbo)      glDeleteBuffers(1, &g->vbo);
    if (g->tex_body)   glDeleteTextures(1, &g->tex_body);
    if (g->tex_lcd[0]) glDeleteTextures(1, &g->tex_lcd[0]);
    if (g->tex_lcd[1]) glDeleteTextures(1, &g->tex_lcd[1]);
    if (g->tex_shadow) glDeleteTextures(1, &g->tex_shadow);
    ClassicCoverFlow *cf = g->cf;
    memset(g, 0, sizeof(*g));
    g->cf = cf;
}

static bool ensure_init(ClassicGpu *g, const ClassicLayout *lay) {
    unsigned gen = present_context_gen();
    if (g->ready && g->ctx_gen == gen) return true;
    if (g->ready) release_gl(g);

    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    g->has_bgra = (ext && strstr(ext, "GL_EXT_texture_format_BGRA8888") != NULL);

    g->prog_tex = link_prog(k_tex_vs, k_tex_fs);
    g->prog_fx  = link_prog(k_fx_vs, k_fx_fs);
    if (!g->prog_tex || !g->prog_fx) {
        release_gl(g);
        return false;
    }

    g->tex_a_pos   = glGetAttribLocation(g->prog_tex, "a_pos");
    g->tex_u_rect  = glGetUniformLocation(g->prog_tex, "u_rect");
    g->tex_u_uv    = glGetUniformLocation(g->prog_tex, "u_uv");
    g->tex_u_sam   = glGetUniformLocation(g->prog_tex, "u_tex");
    g->tex_u_swap  = glGetUniformLocation(g->prog_tex, "u_swap");
    g->tex_u_alpha = glGetUniformLocation(g->prog_tex, "u_alpha");

    g->fx_a_pos   = glGetAttribLocation(g->prog_fx, "a_pos");
    g->fx_u_rect  = glGetUniformLocation(g->prog_fx, "u_rect");
    g->fx_u_col   = glGetUniformLocation(g->prog_fx, "u_col");
    g->fx_u_soft  = glGetUniformLocation(g->prog_fx, "u_soft");

    static const float kQuad[8] = {
        0.0f, 0.0f,  1.0f, 0.0f,
        0.0f, 1.0f,  1.0f, 1.0f
    };
    glGenBuffers(1, &g->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    glBufferData(GL_ARRAY_BUFFER, (long)sizeof(kQuad), kQuad, GL_STATIC_DRAW);

    g->tex_body   = alloc_tex(lay->panel_w, lay->panel_h, g->has_bgra);
    g->tex_lcd[0] = alloc_tex(CLASSIC_LCD_W, CLASSIC_LCD_H, g->has_bgra);
    g->tex_lcd[1] = alloc_tex(CLASSIC_LCD_W, CLASSIC_LCD_H, g->has_bgra);
    /* 12x1 recessed inner-shadow strip for main-menu right showcase edge. */
    uint32_t sh[12];
    for (int i = 0; i < 12; i++) {
        float t = 1.0f - (float)i / 11.0f;
        uint32_t a = (uint32_t)(t * t * 135.0f);
        sh[i] = a << 24;
    }
    g->tex_shadow = alloc_tex(12, 1, g->has_bgra);
    glBindTexture(GL_TEXTURE_2D, g->tex_shadow);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 12, 1,
                    g->has_bgra ? GL_BGRA_EXT : GL_RGBA, GL_UNSIGNED_BYTE, sh);
    g->ctx_gen = gen;
    g->ready = true;
    return true;
}

static void draw_tex_quad_ex(const ClassicGpu *g, unsigned tex,
                             float x, float y, float w, float h,
                             float u0, float v0, float uw, float vh,
                             float alpha, bool blend, int pw, int ph) {
    float rx = (x / (float)pw) * 2.0f - 1.0f;
    float ry = 1.0f - (y / (float)ph) * 2.0f;
    float rw = (w / (float)pw) * 2.0f;
    float rh = -(h / (float)ph) * 2.0f;

    if (blend) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                            GL_ZERO, GL_ONE);
    } else {
        glDisable(GL_BLEND);
    }
    glUseProgram(g->prog_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(g->tex_u_sam, 0);
    glUniform1i(g->tex_u_swap, g->has_bgra ? 0 : 1);
    glUniform1f(g->tex_u_alpha, alpha);
    glUniform4f(g->tex_u_rect, rx, ry, rw, rh);
    glUniform4f(g->tex_u_uv, u0, v0, uw, vh);

    glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    glEnableVertexAttribArray((unsigned)g->tex_a_pos);
    glVertexAttribPointer((unsigned)g->tex_a_pos, 2, GL_FLOAT, 0, 8, (const void *)0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((unsigned)g->tex_a_pos);
    if (blend) glDisable(GL_BLEND);
}

static void draw_tex_quad(const ClassicGpu *g, unsigned tex,
                          float x, float y, float w, float h,
                          float u0, float v0, float uw, float vh,
                          int pw, int ph) {
    draw_tex_quad_ex(g, tex, x, y, w, h, u0, v0, uw, vh, 1.0f, false, pw, ph);
}

static void draw_showcase_slide(const ClassicGpu *g, unsigned tex,
                                float sx, float sy, float sw, float sh,
                                int slide_idx, float t, float alpha, bool blend,
                                int pw, int ph) {
    if (!tex) return;
    /* object-fit: cover for square album art inside portrait (230x326) pane
     * with subtle Ken Burns pan + alternating drift direction. */
    float zoom = 1.14f;
    float vh = 1.0f / zoom;
    float uw = vh * (sw / sh);
    float max_u = 1.0f - uw;
    float max_v = 1.0f - vh;
    if (max_u < 0.0f) max_u = 0.0f;
    if (max_v < 0.0f) max_v = 0.0f;
    float p = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float u0 = (slide_idx & 1) ? (max_u * (0.94f - 0.88f * p))
                               : (max_u * (0.06f + 0.88f * p));
    float v0 = (slide_idx & 2) ? (max_v * (0.85f - 0.70f * p))
                               : (max_v * (0.15f + 0.70f * p));
    draw_tex_quad_ex(g, tex, sx, sy, sw, sh, u0, v0, uw, vh,
                     alpha, blend, pw, ph);
}

static void draw_main_showcase(ClassicGpu *g, ClassicApp *app, uint32_t now_ms,
                               int pw, int ph) {
    /* Full-height right pane from the very top edge of the LCD (half status bar
     * lives on the left pane only, matching classic 6th/7th Gen hardware). */
    float sx = (float)(CLASSIC_LCD_X + CLASSIC_LCD_W / 2);
    float sy = (float)CLASSIC_LCD_Y;
    float sw = (float)(CLASSIC_LCD_W - CLASSIC_LCD_W / 2);
    float sh = (float)CLASSIC_LCD_H;

    const MfView *v = mf_view(app->mf);
    const char *cur_src = NULL;
    const char *prev_src = NULL;
    bool pin_np = (classic_top(app)->sel == 8 && v->playback.song >= 0 &&
                   v->playback.path[0]);
    if (pin_np) {
        cur_src = v->playback.path;
    } else if (app->lib && app->lib->cover_album_count > 0) {
        (void)classic_lib_showcase(app->lib, app->showcase_idx, &cur_src,
                                   NULL, NULL);
        if (app->showcase_prev_idx != app->showcase_idx)
            (void)classic_lib_showcase(app->lib, app->showcase_prev_idx,
                                       &prev_src, NULL, NULL);
    } else if (v->playback.song >= 0 && v->playback.path[0]) {
        cur_src = v->playback.path;
    }

    if (app->showcase_start_ms == 0) app->showcase_start_ms = now_ms;
    uint32_t el = now_ms - app->showcase_start_ms;
    float t_cur = (float)(el % SHOWCASE_SLIDE_MS) / (float)SHOWCASE_SLIDE_MS;
    unsigned cur_tex = classic_cf_cover_tex(g->cf, app, g->has_bgra, cur_src);

    if (!pin_np && prev_src && el < SHOWCASE_FADE_MS) {
        unsigned prev_tex = classic_cf_cover_tex(g->cf, app, g->has_bgra, prev_src);
        float ft = (float)el / (float)SHOWCASE_FADE_MS;
        float alpha = ft * ft * (3.0f - 2.0f * ft);
        draw_showcase_slide(g, prev_tex, sx, sy, sw, sh,
                            app->showcase_prev_idx, 1.0f, 1.0f, false, pw, ph);
        draw_showcase_slide(g, cur_tex, sx, sy, sw, sh,
                            app->showcase_idx, t_cur, alpha, true, pw, ph);
    } else {
        draw_showcase_slide(g, cur_tex, sx, sy, sw, sh,
                            app->showcase_idx, t_cur, 1.0f, false, pw, ph);
    }

    /* Recessed inner shadow cast by the left menu pane */
    draw_tex_quad_ex(g, g->tex_shadow, sx, sy, 12.0f, sh,
                     0.0f, 0.0f, 1.0f, 1.0f, 1.0f, true, pw, ph);
}

static void draw_fx_disc(const ClassicGpu *g, float cx, float cy,
                         float rx_px, float ry_px,
                         float r, float gr, float b, float a, float soft,
                         int pw, int ph) {
    float x = cx - rx_px, y = cy - ry_px;
    float w = rx_px * 2.0f, h = ry_px * 2.0f;
    float nx = (x / (float)pw) * 2.0f - 1.0f;
    float ny = 1.0f - (y / (float)ph) * 2.0f;
    float nw = (w / (float)pw) * 2.0f;
    float nh = -(h / (float)ph) * 2.0f;

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g->prog_fx);
    glUniform4f(g->fx_u_rect, nx, ny, nw, nh);
    glUniform4f(g->fx_u_col, r, gr, b, a);
    glUniform1f(g->fx_u_soft, soft);

    glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    glEnableVertexAttribArray((unsigned)g->fx_a_pos);
    glVertexAttribPointer((unsigned)g->fx_a_pos, 2, GL_FLOAT, 0, 8, (const void *)0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((unsigned)g->fx_a_pos);
    glDisable(GL_BLEND);
}

ClassicGpu *classic_gpu_create(void) {
    ClassicGpu *g = (ClassicGpu *)calloc(1, sizeof(ClassicGpu));
    if (g) g->cf = classic_cf_create();
    return g;
}

void classic_gpu_destroy(ClassicGpu *g) {
    if (!g) return;
    if (g->ready && present_gpu_available() && present_gpu_begin() == 0)
        release_gl(g);
    classic_cf_destroy(g->cf);
    free(g);
}

bool classic_gpu_present(ClassicGpu *g, ClassicApp *app, uint32_t now_ms,
                         bool *anim_more_out) {
    if (anim_more_out) *anim_more_out = false;
    if (!g || !app || !present_gpu_available()) return false;
    if (present_gpu_begin() != 0) return false;

    bool rebuilt = (!g->ready || g->ctx_gen != present_context_gen());
    if (!ensure_init(g, &app->layout)) {
        present_gpu_end();
        return false;
    }
    if (rebuilt) {
        app->body_dirty = true;
        app->dirty = true;
        app->cf_card_dirty = true;
        g->lcd_has_prev = false;
    }

    unsigned fmt = g->has_bgra ? GL_BGRA_EXT : GL_RGBA;
    int pw = app->layout.panel_w;
    int ph = app->layout.panel_h;

    /* 1. Upload static metallic body + wheel ONLY when theme/context changes. */
    if (app->body_dirty) {
        classic_render_bake_body(app);
        glBindTexture(GL_TEXTURE_2D, g->tex_body);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, pw, ph, fmt,
                        GL_UNSIGNED_BYTE, app->body_bg);
        app->body_dirty = false;
    }

    /* 2. Flip double-buffered LCD texture in O(1) when pushing/popping. */
    if (app->lcd_swap_pending) {
        g->lcd_cur ^= 1;
        g->lcd_has_prev = true;
        app->lcd_swap_pending = false;
        app->dirty = true;
    }

    /* 3. Rasterize & upload ONLY the 460x368 LCD when content changed. */
    if (app->dirty) {
        classic_render_lcd(app, now_ms);
        glBindTexture(GL_TEXTURE_2D, g->tex_lcd[g->lcd_cur]);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, CLASSIC_LCD_W, CLASSIC_LCD_H,
                        fmt, GL_UNSIGNED_BYTE, app->lcd_buf);
        app->dirty = false;
    }

    /* 4. Composite static body + Click Wheel GPU shader. */
    draw_tex_quad(g, g->tex_body, 0.0f, 0.0f, (float)pw, (float)ph,
                  0.0f, 0.0f, 1.0f, 1.0f, pw, ph);

    int cx = app->layout.wheel_cx;
    int cy = app->layout.wheel_cy;
    int mid_r = (app->layout.wheel_r_out + app->layout.wheel_r_in) / 2;
    if (app->pressed_zone == WHEEL_CENTER) {
        bool dk = (app->theme == CLASSIC_THEME_BLACK);
        draw_fx_disc(g, (float)cx, (float)cy,
                     (float)(app->layout.center_r - 2),
                     (float)(app->layout.center_r - 2),
                     dk ? 1.0f : 0.0f, dk ? 1.0f : 0.0f, dk ? 1.0f : 0.0f,
                     dk ? 0.14f : 0.16f, 0.10f, pw, ph);
    } else if (app->pressed_zone >= WHEEL_MENU &&
               app->pressed_zone <= WHEEL_NEXT) {
        float bx = (float)cx, by = (float)cy;
        if (app->pressed_zone == WHEEL_MENU)      by -= (float)mid_r;
        else if (app->pressed_zone == WHEEL_PLAY) by += (float)mid_r;
        else if (app->pressed_zone == WHEEL_PREV) bx -= (float)mid_r;
        else if (app->pressed_zone == WHEEL_NEXT) bx += (float)mid_r;
        draw_fx_disc(g, bx, by, 38.0f, 28.0f,
                     0.20f, 0.56f, 0.94f, 0.24f, 0.75f, pw, ph);
    }

    bool anim_more = false;
    if (app->wheel_glow_until_ms &&
        (int32_t)(app->wheel_glow_until_ms - now_ms) > 0) {
        float alpha = (float)(app->wheel_glow_until_ms - now_ms) / 220.0f;
        if (alpha > 1.0f) alpha = 1.0f;
        float gx = (float)cx + cosf(app->wheel_glow_angle) *
                                   (float)(app->layout.wheel_r_out - 14);
        float gy = (float)cy + sinf(app->wheel_glow_angle) *
                                   (float)(app->layout.wheel_r_out - 14);
        draw_fx_disc(g, gx, gy, 18.0f, 18.0f,
                     0.25f, 0.62f, 0.98f, alpha * 0.65f, 0.90f, pw, ph);
        anim_more = true;
    }

    /* 5. Composite LCD viewport (60 fps hardware slide when anim_dir != 0). */
    bool sliding = false;
    float shift = 0.0f;
    if (app->anim_dir && g->lcd_has_prev) {
        uint32_t el = now_ms - app->anim_start_ms;
        if (el < GPU_ANIM_DUR_MS) {
            float t = (float)el / (float)GPU_ANIM_DUR_MS;
            float inv = 1.0f - t;
            float ease = 1.0f - inv * inv * inv;
            shift = ease * (float)CLASSIC_LCD_W;
            sliding = true;
            anim_more = true;
        } else {
            app->anim_dir = 0;
        }
    }

    if (sliding) {
        float bar_v = (float)CLASSIC_BAR_H / (float)CLASSIC_LCD_H;
        /* Pinned status bar */
        draw_tex_quad(g, g->tex_lcd[g->lcd_cur],
                      (float)CLASSIC_LCD_X, (float)CLASSIC_LCD_Y,
                      (float)CLASSIC_LCD_W, (float)CLASSIC_BAR_H,
                      0.0f, 0.0f, 1.0f, bar_v, pw, ph);
        /* Scissored horizontal GPU slide for LCD body */
        glEnable(GL_SCISSOR_TEST);
        glScissor(CLASSIC_LCD_X, ph - (CLASSIC_LCD_Y + CLASSIC_LCD_H),
                  CLASSIC_LCD_W, CLASSIC_BODY_H);
        unsigned prev_t = g->tex_lcd[1 - g->lcd_cur];
        unsigned cur_t  = g->tex_lcd[g->lcd_cur];
        float old_x = (app->anim_dir > 0)
                          ? ((float)CLASSIC_LCD_X - shift)
                          : ((float)CLASSIC_LCD_X + shift);
        float new_x = (app->anim_dir > 0)
                          ? ((float)CLASSIC_LCD_X + (float)CLASSIC_LCD_W - shift)
                          : ((float)CLASSIC_LCD_X - (float)CLASSIC_LCD_W + shift);
        draw_tex_quad(g, prev_t, old_x, (float)CLASSIC_BODY_Y,
                      (float)CLASSIC_LCD_W, (float)CLASSIC_BODY_H,
                      0.0f, bar_v, 1.0f, 1.0f - bar_v, pw, ph);
        draw_tex_quad(g, cur_t, new_x, (float)CLASSIC_BODY_Y,
                      (float)CLASSIC_LCD_W, (float)CLASSIC_BODY_H,
                      0.0f, bar_v, 1.0f, 1.0f - bar_v, pw, ph);
        glDisable(GL_SCISSOR_TEST);
    } else {
        draw_tex_quad(g, g->tex_lcd[g->lcd_cur],
                      (float)CLASSIC_LCD_X, (float)CLASSIC_LCD_Y,
                      (float)CLASSIC_LCD_W, (float)CLASSIC_LCD_H,
                      0.0f, 0.0f, 1.0f, 1.0f, pw, ph);
        if (!app->power_dialog_open && g->cf) {
            ClassicScreenKind sk = classic_top(app)->kind;
            if (sk == SCR_COVERFLOW) {
                if (classic_cf_step(app, now_ms)) anim_more = true;
                classic_cf_draw_gl(g->cf, app, g->has_bgra, pw, ph);
            } else if (sk == SCR_NOW_PLAYING) {
                classic_cf_draw_np_gl(g->cf, app, g->has_bgra, pw, ph);
            } else if (sk == SCR_MAIN) {
                draw_main_showcase(g, app, now_ms, pw, ph);
                anim_more = true;
            }
        }
    }

    present_gpu_end();
    app->wheel_dirty = false;
    if (anim_more_out) *anim_more_out = anim_more;
    return true;
}
