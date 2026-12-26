// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_coverflow.c - 3D perspective GLES2 Cover Flow + 16-slot texture LRU
 * + 3D Y-axis flip card showing album tracks (zero LVGL, Mali-450 ready). */
#include "classic_coverflow.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "classic_art.h"
#include "classic_font.h"
#include "classic_gfx.h"
#include "classic_gl_es2.h"
#include "classic_i18n.h"
#include "classic_library.h"
#include "musicos_platform/present.h"

#define CF_TEX_SLOTS 16
#define CF_CARD_W    360
#define CF_CARD_H    244
#define CF_CARD_ROWS 5
#define CF_PI        3.14159265358979323846f

typedef struct CfTexSlot {
    char     src[MF_MAX_PATH];
    unsigned tex;
    int      w;
    int      h;
    uint32_t last_use;
} CfTexSlot;

struct ClassicCoverFlow {
    unsigned  ctx_gen;
    bool      ready;
    bool      has_bgra;
    unsigned  prog;
    unsigned  vbo;
    int       a_pos;
    int       u_mvp;
    int       u_tex;
    int       u_swap;
    int       u_shade;
    int       u_refl;

    unsigned  tex_placeholder;
    unsigned  tex_card;
    uint32_t *card_px;

    CfTexSlot slots[CF_TEX_SLOTS];
    uint32_t  clock;
};

static const char *const k_cf_vs =
    "attribute vec2 a_pos;\n"
    "uniform mat4 u_mvp;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  vec2 uv = a_pos * 1.032 - 0.016;\n"
    "  vec2 p = uv * 2.0 - 1.0;\n"
    "  gl_Position = u_mvp * vec4(p.x, -p.y, 0.0, 1.0);\n"
    "  v_uv = uv;\n"
    "}\n";

static const char *const k_cf_fs =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform int u_swap;\n"
    "uniform float u_shade;\n"
    "uniform int u_refl;\n"
    "void main() {\n"
    "  float ex = min(v_uv.x, 1.0 - v_uv.x);\n"
    "  float ey = min(v_uv.y, 1.0 - v_uv.y);\n"
    "  float edge = smoothstep(-0.004, 0.008, ex) * smoothstep(-0.004, 0.008, ey);\n"
    "  if (edge <= 0.001) discard;\n"
    "  vec2 uv = (u_refl != 0) ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;\n"
    "  vec4 c = texture2D(u_tex, clamp(uv, 0.0, 1.0));\n"
    "  vec3 rgb = (u_swap != 0) ? c.bgr : c.rgb;\n"
    "  rgb *= u_shade;\n"
    "  if (u_refl != 0) {\n"
    "    float fade = clamp(1.0 - max(v_uv.y, 0.0) * 1.95, 0.0, 1.0);\n"
    "    gl_FragColor = vec4(rgb, edge * fade * fade * 0.48);\n"
    "  } else {\n"
    "    gl_FragColor = vec4(rgb, edge);\n"
    "  }\n"
    "}\n";

static unsigned cf_compile(unsigned type, const char *src) {
    unsigned s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    int ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(s); return 0; }
    return s;
}

static unsigned cf_link(const char *vs_s, const char *fs_s) {
    unsigned vs = cf_compile(GL_VERTEX_SHADER, vs_s);
    unsigned fs = cf_compile(GL_FRAGMENT_SHADER, fs_s);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    unsigned p = glCreateProgram();
    if (!p) { glDeleteShader(vs); glDeleteShader(fs); return 0; }
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    int ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    return p;
}

static bool is_pot(int v) { return v > 0 && (v & (v - 1)) == 0; }

static unsigned make_tex(int w, int h, const void *px, bool has_bgra) {
    bool mip = (px != NULL && is_pot(w) && is_pot(h));
    unsigned t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    unsigned fmt = has_bgra ? GL_BGRA_EXT : GL_RGBA;
    glTexImage2D(GL_TEXTURE_2D, 0, (int)fmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, px);
    if (mip) glGenerateMipmap(GL_TEXTURE_2D);
    return t;
}

/* Column-major 4x4 matrix multiply: out = a * b */
static void mat4_mul(float out[16], const float a[16], const float b[16]) {
    float r[16];
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    memcpy(out, r, sizeof(r));
}

static void mat4_persp(float m[16], float fov_rad, float aspect,
                       float znear, float zfar) {
    memset(m, 0, 16 * sizeof(float));
    float f = 1.0f / tanf(fov_rad * 0.5f);
    m[0]  = f / aspect;
    m[5]  = f;
    m[10] = (zfar + znear) / (znear - zfar);
    m[11] = -1.0f;
    m[14] = (2.0f * zfar * znear) / (znear - zfar);
}

static void mat4_tr_ry_sc(float m[16], float tx, float ty, float tz,
                          float ry_rad, float sx, float sy) {
    float c = cosf(ry_rad);
    float s = sinf(ry_rad);
    memset(m, 0, 16 * sizeof(float));
    /* T * Ry * S */
    m[0]  =  c * sx;
    m[2]  = -s * sx;
    m[5]  =  sy;
    m[8]  =  s;
    m[10] =  c;
    m[12] =  tx;
    m[13] =  ty;
    m[14] =  tz;
    m[15] =  1.0f;
}

ClassicCoverFlow *classic_cf_create(void) {
    ClassicCoverFlow *cf = (ClassicCoverFlow *)calloc(1, sizeof(*cf));
    if (!cf) return NULL;
    cf->card_px = (uint32_t *)calloc(CF_CARD_W * CF_CARD_H, 4u);
    if (!cf->card_px) {
        free(cf);
        return NULL;
    }
    return cf;
}

void classic_cf_release_gl(ClassicCoverFlow *cf) {
    if (!cf || !cf->ready) return;
    if (cf->prog) glDeleteProgram(cf->prog);
    if (cf->vbo)  glDeleteBuffers(1, &cf->vbo);
    if (cf->tex_placeholder) glDeleteTextures(1, &cf->tex_placeholder);
    if (cf->tex_card) glDeleteTextures(1, &cf->tex_card);
    for (int i = 0; i < CF_TEX_SLOTS; i++) {
        if (cf->slots[i].tex) glDeleteTextures(1, &cf->slots[i].tex);
        memset(&cf->slots[i], 0, sizeof(cf->slots[i]));
    }
    cf->prog = cf->vbo = cf->tex_placeholder = cf->tex_card = 0;
    cf->ready = false;
}

void classic_cf_destroy(ClassicCoverFlow *cf) {
    if (!cf) return;
    classic_cf_release_gl(cf);
    free(cf->card_px);
    free(cf);
}

static bool cf_ensure_gl(ClassicCoverFlow *cf, bool has_bgra) {
    unsigned gen = present_context_gen();
    if (cf->ready && cf->ctx_gen == gen) return true;
    if (cf->ready) classic_cf_release_gl(cf);

    cf->has_bgra = has_bgra;
    cf->prog = cf_link(k_cf_vs, k_cf_fs);
    if (!cf->prog) return false;
    cf->a_pos   = glGetAttribLocation(cf->prog, "a_pos");
    cf->u_mvp   = glGetUniformLocation(cf->prog, "u_mvp");
    cf->u_tex   = glGetUniformLocation(cf->prog, "u_tex");
    cf->u_swap  = glGetUniformLocation(cf->prog, "u_swap");
    cf->u_shade = glGetUniformLocation(cf->prog, "u_shade");
    cf->u_refl  = glGetUniformLocation(cf->prog, "u_refl");

    static const float kQuad[8] = {
        0.0f, 0.0f,  1.0f, 0.0f,
        0.0f, 1.0f,  1.0f, 1.0f
    };
    glGenBuffers(1, &cf->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, cf->vbo);
    glBufferData(GL_ARRAY_BUFFER, (long)sizeof(kQuad), kQuad, GL_STATIC_DRAW);

    /* Bake 256x256 (POT for trilinear mipmaps) vinyl disc placeholder once. */
    const int psz = 256;
    uint32_t *ph = (uint32_t *)calloc((size_t)(psz * psz), 4u);
    if (ph) {
        ClassicCanvas c;
        cg_init(&c, ph, psz, psz);
        cg_draw_cover_placeholder(&c, 0, 0, psz, true);
        cf->tex_placeholder = make_tex(psz, psz, ph, has_bgra);
        free(ph);
    }
    cf->tex_card = make_tex(CF_CARD_W, CF_CARD_H, NULL, has_bgra);
    cf->ctx_gen = gen;
    cf->ready = true;
    return true;
}

static unsigned cf_get_cover_tex(ClassicCoverFlow *cf, ClassicApp *app,
                                 const char *src) {
    if (!src || !src[0]) return cf->tex_placeholder;
    cf->clock++;
    for (int i = 0; i < CF_TEX_SLOTS; i++) {
        if (cf->slots[i].tex && strcmp(cf->slots[i].src, src) == 0) {
            cf->slots[i].last_use = cf->clock;
            return cf->slots[i].tex;
        }
    }
    ClassicArtImage img;
    if (!classic_art_get(app->art, app->mf, src, 256, &img))
        return cf->tex_placeholder;

    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < CF_TEX_SLOTS; i++) {
        if (!cf->slots[i].tex) { victim = i; break; }
        if (cf->slots[i].last_use < oldest) {
            oldest = cf->slots[i].last_use;
            victim = i;
        }
    }
    CfTexSlot *s = &cf->slots[victim];
    if (s->tex && (s->w != img.w || s->h != img.h)) {
        glDeleteTextures(1, &s->tex);
        s->tex = 0;
    }
    if (!s->tex) {
        s->tex = make_tex(img.w, img.h, img.pixels, cf->has_bgra);
    } else {
        glBindTexture(GL_TEXTURE_2D, s->tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        unsigned fmt = cf->has_bgra ? GL_BGRA_EXT : GL_RGBA;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img.w, img.h, fmt,
                        GL_UNSIGNED_BYTE, img.pixels);
        if (is_pot(img.w) && is_pot(img.h)) glGenerateMipmap(GL_TEXTURE_2D);
    }
    snprintf(s->src, sizeof(s->src), "%s", src);
    s->w = img.w;
    s->h = img.h;
    s->last_use = cf->clock;
    return s->tex;
}

static void render_flip_card(ClassicCoverFlow *cf, ClassicApp *app) {
    if (!app->lib || app->cf_target < 0 || app->cf_target >= app->lib->album_count)
        return;
    const ClassicAlbum *alb = &app->lib->albums[app->cf_target];
    ClassicCanvas c;
    cg_init(&c, cf->card_px, CF_CARD_W, CF_CARD_H);

    cg_vgrad_rect(&c, 0, 0, CF_CARD_W, CF_CARD_H,
                  cg_rgb(248, 250, 254), cg_rgb(232, 237, 245));
    /* Header band */
    cg_gloss_bar(&c, 0, 0, CF_CARD_W, 44,
                 cg_rgb(54, 62, 76), cg_rgb(36, 42, 54),
                 cg_rgb(26, 31, 40), cg_rgb(34, 40, 50));
    classic_font_set_bold(app->font, true);
    classic_font_draw(app->font, &c, 12, 11, 18, cg_rgb(246, 248, 252),
                      classic_localize_unknown(alb->name), CF_CARD_W - 24);
    classic_font_set_bold(app->font, false);

    int *idx = (int *)malloc(sizeof(int) * 256u);
    int n = 0;
    if (idx) {
        n = classic_lib_tracks_for_album(app->lib, app->mf, alb->name, "",
                                         idx, 256);
    }
    if (app->cf_track_sel >= n) app->cf_track_sel = n > 0 ? n - 1 : 0;
    if (app->cf_track_sel < 0) app->cf_track_sel = 0;
    if (app->cf_track_sel < app->cf_track_scroll)
        app->cf_track_scroll = app->cf_track_sel;
    if (app->cf_track_sel >= app->cf_track_scroll + CF_CARD_ROWS)
        app->cf_track_scroll = app->cf_track_sel - CF_CARD_ROWS + 1;

    int cur_song = mf_view(app->mf)->playback.song;
    int row_h = (CF_CARD_H - 44) / CF_CARD_ROWS;
    for (int i = 0; i < CF_CARD_ROWS; i++) {
        int r = app->cf_track_scroll + i;
        if (r >= n) break;
        int ry = 44 + i * row_h;
        bool sel = (r == app->cf_track_sel);
        if (sel) {
            cg_gloss_bar(&c, 0, ry, CF_CARD_W, row_h,
                         cg_rgb(96, 174, 248), cg_rgb(48, 134, 232),
                         cg_rgb(26, 110, 214), cg_rgb(44, 128, 228));
        } else {
            cg_hline(&c, 10, ry + row_h - 1, CF_CARD_W - 20, cg_rgb(218, 224, 232));
        }
        const MfTrackInfo *t = mf_lib_row_at(app->mf, idx[r]);
        if (!t) continue;
        int tx = 12;
        if (idx[r] == cur_song) {
            cg_icon_play(&c, tx, ry + 13, 12,
                         sel ? cg_rgb(255, 255, 255) : cg_rgb(36, 118, 218));
            tx += 18;
        }
        char dur[16] = "";
        int rw_avail = CF_CARD_W - tx - 12;
        if (t->duration_ms > 0) {
            int s = (int)(t->duration_ms / 1000);
            snprintf(dur, sizeof(dur), "%d:%02d", s / 60, s % 60);
            classic_font_draw_right(app->font, &c, CF_CARD_W - 12, ry + 11, 15,
                                    sel ? cg_rgb(232, 244, 255) : cg_rgb(106, 116, 130),
                                    dur);
            rw_avail -= classic_font_measure(app->font, 15, dur) + 10;
        }
        classic_font_set_bold(app->font, true);
        classic_font_draw(app->font, &c, tx, ry + 10, 17,
                          sel ? cg_rgb(255, 255, 255) : cg_rgb(24, 28, 36),
                          t->title[0] ? t->title : t->path, rw_avail);
        classic_font_set_bold(app->font, false);
    }
    cg_rect_outline(&c, 0, 0, CF_CARD_W, CF_CARD_H, cg_rgb(112, 124, 144));
    free(idx);

    glBindTexture(GL_TEXTURE_2D, cf->tex_card);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    unsigned fmt = cf->has_bgra ? GL_BGRA_EXT : GL_RGBA;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, CF_CARD_W, CF_CARD_H, fmt,
                    GL_UNSIGNED_BYTE, cf->card_px);
    app->cf_card_dirty = false;
}

static void draw_cf_quad(const ClassicCoverFlow *cf, const float mvp[16],
                         unsigned tex, float shade, bool refl) {
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                        GL_ZERO, GL_ONE);
    glUseProgram(cf->prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(cf->u_tex, 0);
    glUniform1i(cf->u_swap, cf->has_bgra ? 0 : 1);
    glUniform1f(cf->u_shade, shade);
    glUniform1i(cf->u_refl, refl ? 1 : 0);
    glUniformMatrix4fv(cf->u_mvp, 1, 0, mvp);

    glBindBuffer(GL_ARRAY_BUFFER, cf->vbo);
    glEnableVertexAttribArray((unsigned)cf->a_pos);
    glVertexAttribPointer((unsigned)cf->a_pos, 2, GL_FLOAT, 0, 8, (const void *)0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((unsigned)cf->a_pos);
    glDisable(GL_BLEND);
}

bool classic_cf_step(ClassicApp *app, uint32_t now_ms) {
    if (!app || classic_top(app)->kind != SCR_COVERFLOW) return false;
    uint32_t dt_ms = app->cf_last_ms ? (now_ms - app->cf_last_ms) : 16u;
    if (dt_ms > 80u) dt_ms = 80u;
    app->cf_last_ms = now_ms;
    float dt = (float)dt_ms * 0.001f;

    bool moving = false;
    float diff = (float)app->cf_target - app->cf_pos;
    if (fabsf(diff) > 0.004f) {
        float k = 1.0f - expf(-dt * 14.0f);
        app->cf_pos += diff * k;
        moving = true;
    } else {
        app->cf_pos = (float)app->cf_target;
    }

    float ftarget = app->cf_flipped ? 1.0f : 0.0f;
    float fdiff = ftarget - app->cf_flip_t;
    if (fabsf(fdiff) > 0.006f) {
        float step = dt / 0.24f;
        if (fdiff > 0.0f) {
            app->cf_flip_t += step;
            if (app->cf_flip_t > 1.0f) app->cf_flip_t = 1.0f;
        } else {
            app->cf_flip_t -= step;
            if (app->cf_flip_t < 0.0f) app->cf_flip_t = 0.0f;
        }
        moving = true;
    } else {
        app->cf_flip_t = ftarget;
    }
    return moving;
}

static void draw_one_cover(ClassicCoverFlow *cf, ClassicApp *app,
                           const float proj[16], int album_idx) {
    float d = (float)album_idx - app->cf_pos;
    float ad = fabsf(d);
    if (ad > 6.5f) return;

    /* Smooth cubic blend between center hero cover and angled side stacks. */
    float s = ad < 1.0f ? (ad * ad * (3.0f - 2.0f * ad)) : 1.0f;
    float sign = d < 0.0f ? -1.0f : (d > 0.0f ? 1.0f : 0.0f);
    float tx = sign * (s * 0.72f + (ad > 1.0f ? (ad - 1.0f) * 0.30f : 0.0f));
    float tz = -1.90f - s * 0.62f - (ad > 1.0f ? (ad - 1.0f) * 0.06f : 0.0f);
    float ry = -sign * s * (62.0f * CF_PI / 180.0f);
    float shade = 1.0f - s * 0.34f - (ad > 1.0f ? (ad - 1.0f) * 0.06f : 0.0f);
    if (shade < 0.22f) shade = 0.22f;
    if (app->cf_flip_t > 0.0f && album_idx != app->cf_target)
        shade *= (1.0f - app->cf_flip_t * 0.55f);

    float half_sz = 0.54f;
    float ty = 0.14f;

    /* If this is the center cover and flip is active: 0..0.5 rotates cover to
     * 90 deg; 0.5..1.0 rotates the track-list card from -90 deg to 0 deg! */
    bool is_center = (album_idx == app->cf_target && app->cf_flip_t > 0.001f);
    if (is_center && app->cf_flip_t >= 0.5f) {
        if (app->cf_card_dirty) render_flip_card(cf, app);
        float ft = (app->cf_flip_t - 0.5f) * 2.0f;
        float flip_ry = -(1.0f - ft) * (CF_PI * 0.5f);
        float card_sx = half_sz + ft * 0.42f;
        float card_sy = half_sz + ft * 0.09f;
        float model[16], mvp[16];
        mat4_tr_ry_sc(model, tx, 0.0f, -1.78f, flip_ry, card_sx, card_sy);
        mat4_mul(mvp, proj, model);
        draw_cf_quad(cf, mvp, cf->tex_card, 1.0f, false);
        return;
    }

    if (is_center) {
        float ft = app->cf_flip_t * 2.0f;
        ry += ft * (CF_PI * 0.5f);
    }

    unsigned tex = cf_get_cover_tex(cf, app, app->lib->albums[album_idx].cover_src);
    float model[16], mvp[16];

    /* Floor reflection (only when not flipped past 45 deg) */
    if (!is_center || app->cf_flip_t < 0.35f) {
        mat4_tr_ry_sc(model, tx, ty - half_sz * 2.0f - 0.015f, tz,
                      ry, half_sz, half_sz);
        mat4_mul(mvp, proj, model);
        draw_cf_quad(cf, mvp, tex, shade, true);
    }

    /* Main cover quad */
    mat4_tr_ry_sc(model, tx, ty, tz, ry, half_sz, half_sz);
    mat4_mul(mvp, proj, model);
    draw_cf_quad(cf, mvp, tex, shade, false);
}

void classic_cf_draw_gl(ClassicCoverFlow *cf, ClassicApp *app,
                        bool has_bgra, int panel_w, int panel_h) {
    if (!cf || !app || !app->lib || app->lib->album_count <= 0) return;
    if (!cf_ensure_gl(cf, has_bgra)) return;

    int stage_x = CLASSIC_LCD_X;
    int stage_y = CLASSIC_BODY_Y;
    int stage_w = CLASSIC_LCD_W;
    int stage_h = CLASSIC_BODY_H - 58; /* Leave bottom 58 px for caption */
    int gl_y = panel_h - (stage_y + stage_h);

    glViewport(stage_x, gl_y, stage_w, stage_h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(stage_x, gl_y, stage_w, stage_h);

    float proj[16];
    mat4_persp(proj, 42.0f * CF_PI / 180.0f,
               (float)stage_w / (float)stage_h, 0.2f, 20.0f);

    int total = app->lib->album_count;
    int center = (int)floorf(app->cf_pos + 0.5f);
    if (center < 0) center = 0;
    if (center >= total) center = total - 1;

    /* Painter's order: far left -> near left, far right -> near right, center */
    int lo = center - 6;
    if (lo < 0) lo = 0;
    int hi = center + 6;
    if (hi >= total) hi = total - 1;

    for (int i = lo; i < center; i++)
        draw_one_cover(cf, app, proj, i);
    for (int i = hi; i > center; i--)
        draw_one_cover(cf, app, proj, i);
    draw_one_cover(cf, app, proj, center);

    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, panel_w, panel_h);
}

unsigned classic_cf_cover_tex(ClassicCoverFlow *cf, ClassicApp *app,
                              bool has_bgra, const char *src) {
    if (!cf || !app || !cf_ensure_gl(cf, has_bgra)) return 0;
    return cf_get_cover_tex(cf, app, src);
}

void classic_cf_draw_np_gl(ClassicCoverFlow *cf, ClassicApp *app,
                           bool has_bgra, int panel_w, int panel_h) {
    if (!cf || !app || !cf_ensure_gl(cf, has_bgra)) return;
    const MfView *v = mf_view(app->mf);
    const char *src = (v->playback.song >= 0 && v->playback.path[0])
                          ? v->playback.path : NULL;
    unsigned tex = cf_get_cover_tex(cf, app, src);
    if (!tex) return;

    int stage_x = CLASSIC_LCD_X + 4;
    int stage_y = CLASSIC_BODY_Y + 8;
    int stage_w = 196;
    int stage_h = 252;
    int gl_y = panel_h - (stage_y + stage_h);

    glViewport(stage_x, gl_y, stage_w, stage_h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(stage_x, gl_y, stage_w, stage_h);

    float proj[16], model[16], mvp[16];
    mat4_persp(proj, 36.0f * CF_PI / 180.0f,
               (float)stage_w / (float)stage_h, 0.2f, 20.0f);

    float half_sz = 0.56f;
    float tx = 0.02f;
    float ty = 0.14f;
    float tz = -2.44f;
    float ry = 22.0f * CF_PI / 180.0f;

    /* Perspective floor reflection tucked slightly behind cover's AA bottom */
    mat4_tr_ry_sc(model, tx, ty - half_sz * 2.0f + 0.008f, tz,
                  ry, half_sz, half_sz);
    mat4_mul(mvp, proj, model);
    draw_cf_quad(cf, mvp, tex, 0.92f, true);

    /* Main tilted Now Playing album cover */
    mat4_tr_ry_sc(model, tx, ty, tz, ry, half_sz, half_sz);
    mat4_mul(mvp, proj, model);
    draw_cf_quad(cf, mvp, tex, 1.0f, false);

    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, panel_w, panel_h);
}
