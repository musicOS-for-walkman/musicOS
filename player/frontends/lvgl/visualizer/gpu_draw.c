/* visualizer/gpu_draw.c - the GPU side of scene.h.
 *
 * Slices are collected and drawn together as coloured triangles; a picture is
 * one textured quad.  The programs stay for the life of the context, because
 * building them again makes opening a view slow on the device.
 *
 * The caller owns the surface (gpu_scene_claim + display_set_gpu_render).
 */
#include "frontends/lvgl/visualizer/scene.h"
#include "frontends/lvgl/ui/gl_common.h"
#include "frontends/lvgl/ui/gl_es2.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "musicos_platform/present.h"

#include <stddef.h>
#include <string.h>

#define SCR_W (UI_SCREEN_W * ui_scale())
#define SCR_H (UI_SCREEN_H * ui_scale())
#define MAX_VERTS 6144

typedef struct { float x, y; uint8_t c[4]; } Vert;

static unsigned g_slice, g_image, g_quad, g_gen;
static int s_pos, s_rgba, s_size;
static int i_pos, i_uv, i_mvp, i_tex, i_uvr, i_opa;
static Vert g_v[MAX_VERTS];
static int g_n;

static const char *VS_SLICE =
    "attribute vec2 a_pos;\n"
    "attribute vec4 a_rgba;\n"
    "uniform vec2 u_size;\n"
    "varying vec4 v_rgba;\n"
    "void main() {\n"
    "    v_rgba = a_rgba;\n"
    "    gl_Position = vec4(a_pos.x * u_size.x - 1.0,\n"
    "                       1.0 - a_pos.y * u_size.y, 0.0, 1.0);\n"
    "}\n";
static const char *FS_SLICE =
    "precision mediump float;\n"
    "varying vec4 v_rgba;\n"
    "void main() { gl_FragColor = v_rgba; }\n";
static const char *VS_IMAGE =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "varying vec2 v_uv;\n"
    "void main() { v_uv = a_uv; gl_Position = u_mvp * vec4(a_pos, 0.0, 1.0); }\n";
/* The pictures are BGRA with straight alpha, as LVGL draws them. */
static const char *FS_IMAGE =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec4 u_uvr;\n"
    "uniform float u_opa;\n"
    "void main() {\n"
    "    vec4 t = texture2D(u_tex, u_uvr.xy + v_uv * u_uvr.zw);\n"
    "    gl_FragColor = vec4(t.bgr, t.a * u_opa);\n"
    "}\n";

static void share_with_overlays(void) {
    overlay_tex_bind_gl(g_image, g_quad, i_pos, i_uv, i_mvp, i_tex, i_uvr);
}

int vis_gpu_context_lost(void) {
    return !gl_common_context_ok(g_gen);
}

int vis_gpu_open(void) {
    if (present_gpu_begin() != 0) return -1;
    if (g_image && vis_gpu_context_lost()) {
        overlay_tex_forget_gl();
        g_image = g_slice = g_quad = 0;
    }
    if (!g_image) {
        g_slice = gl_common_link_program(VS_SLICE, FS_SLICE, "visualizer slice");
        g_image = gl_common_link_program(VS_IMAGE, FS_IMAGE, "visualizer image");
        g_quad = gl_common_create_unit_quad_vbo();
        if (!g_slice || !g_image || !g_quad) {
            g_image = 0;
            return -1;
        }
        s_pos = glGetAttribLocation(g_slice, "a_pos");
        s_rgba = glGetAttribLocation(g_slice, "a_rgba");
        s_size = glGetUniformLocation(g_slice, "u_size");
        i_pos = glGetAttribLocation(g_image, "a_pos");
        i_uv = glGetAttribLocation(g_image, "a_uv");
        i_mvp = glGetUniformLocation(g_image, "u_mvp");
        i_tex = glGetUniformLocation(g_image, "u_tex");
        i_uvr = glGetUniformLocation(g_image, "u_uvr");
        i_opa = glGetUniformLocation(g_image, "u_opa");
        g_gen = present_context_gen();
    }
    share_with_overlays();
    return 0;
}

void vis_gpu_close(void) {
    if (vis_gpu_context_lost()) {
        overlay_tex_forget_gl();
        return;
    }
    if (present_gpu_begin() != 0) return;
    glFinish();
    overlay_tex_release_gl();
}

static void put(float x, float y, uint32_t rgb, float a) {
    a = a < 0 ? 0 : a > 1 ? 1 : a;
    const float k = (float)ui_scale();
    g_v[g_n++] = (Vert){ x * k, y * k,
                         { (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8),
                           (uint8_t)rgb, (uint8_t)(a * 255.0f + 0.5f) } };
}

static void flush(void) {
    if (!g_n) return;
    glUseProgram(g_slice);
    glUniform2f(s_size, 2.0f / (float)SCR_W, 2.0f / (float)SCR_H);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray((unsigned)s_pos);
    glVertexAttribPointer((unsigned)s_pos, 2, GL_FLOAT, 0, sizeof(Vert), g_v);
    glEnableVertexAttribArray((unsigned)s_rgba);
    glVertexAttribPointer((unsigned)s_rgba, 4, GL_UNSIGNED_BYTE, 1,
                          sizeof(Vert), (const uint8_t *)g_v + offsetof(Vert, c));
    glDrawArrays(GL_TRIANGLES, 0, g_n);
    g_n = 0;
}

void vis_gpu_slice(const VisSlice *q) {
    if (g_n + 6 > MAX_VERTS) flush();
    put(q->x0, q->top0, q->rgb, q->a_top);
    put(q->x0, q->bottom0, q->rgb, q->a_bottom);
    put(q->x1, q->top1, q->rgb, q->a_top);
    put(q->x1, q->top1, q->rgb, q->a_top);
    put(q->x0, q->bottom0, q->rgb, q->a_bottom);
    put(q->x1, q->bottom1, q->rgb, q->a_bottom);
}

void vis_gpu_clear(uint32_t rgb) {
    glClearColor((float)(rgb >> 16 & 255) / 255.0f,
                 (float)(rgb >> 8 & 255) / 255.0f, (float)(rgb & 255) / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

void vis_gpu_image(VisImage *img, const VisPlace *p, float opa) {
    flush();
    glActiveTexture(GL_TEXTURE0);
    if (!img->tex || img->seen != img->version) {
        /* A new picture in full: changing part of one that is still on screen
         * makes the driver copy all of it first. */
        img->tex_w = 0;
        gl_common_upload_rgba(&img->tex, &img->tex_w, &img->tex_h, img->w,
                              img->h, img->data, 1);
        img->seen = img->version;
    }
    const float kx = 2.0f * (float)ui_scale() / (float)SCR_W;
    const float ky = -2.0f * (float)ui_scale() / (float)SCR_H;
    const float m[16] = { p->a * kx, p->b * ky, 0, 0, p->c * kx, p->d * ky, 0, 0,
                          0, 0, 1, 0, p->e * kx - 1.0f, p->f * ky + 1.0f, 0, 1 };
    glUseProgram(g_image);
    glUniformMatrix4fv(i_mvp, 1, 0, m);
    glUniform1i(i_tex, 0);
    glUniform4f(i_uvr, 0, 0, 1, 1);
    glUniform1f(i_opa, opa);
    glBindTexture(GL_TEXTURE_2D, img->tex);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindBuffer(GL_ARRAY_BUFFER, g_quad);
    glEnableVertexAttribArray((unsigned)i_pos);
    glVertexAttribPointer((unsigned)i_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)i_uv);
    glVertexAttribPointer((unsigned)i_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vis_gpu_image_free(VisImage *img) {
    if (img->tex && g_image && !vis_gpu_context_lost() && present_gpu_begin() == 0) {
        glBindTexture(GL_TEXTURE_2D, 0);
        glDeleteTextures(1, &img->tex);
    }
    img->tex = 0;
}

int vis_gpu_frame(double now_ms, void (*draw)(VisScene *s, void *ctx), void *ctx) {
    if (!g_image || !gl_common_frame_begin()) return 0;
    VisScene s = { .gpu = 1 };
    g_n = 0;
    glViewport(0, 0, SCR_W, SCR_H);
    glDisable(GL_DEPTH_TEST);
    draw(&s, ctx);
    flush();
    /* The floating layers are drawn with the same program. */
    glUseProgram(g_image);
    glUniform1f(i_opa, 1.0f);
    gl_common_frame_end(now_ms);
    return 1;
}
