/* ui/gl_common.c - see gl_common.h. */
#include "frontends/lvgl/ui/gl_common.h"

#include <stddef.h>
#include <string.h>

#include "shared/log.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/gl_es2.h"
#include "frontends/lvgl/ui/overlay_tex.h"

void gl_common_overlay_flush(double now_ms) {
    /* The floating layers are child objects of the LVGL screen, but the scene
     * bypasses the LVGL flush, so nothing would put them on screen otherwise.
     * update() re-snapshots the layers that are due; draw() composites the
     * textures above whatever the scene just drew. */
    overlay_tex_update(now_ms);
    overlay_tex_draw();
}

int gl_common_context_ok(unsigned ctx_gen) {
    return present_context_gen() == ctx_gen;
}

int gl_common_frame_begin(void) {
    return present_gpu_begin() == 0 ? 1 : 0;
}

void gl_common_frame_end(double now_ms) {
    gl_common_overlay_flush(now_ms);
    present_gpu_end();
}

int gl_common_scene_frame(double now_ms, GlCommonDraw draw, void *ctx) {
    if (!draw) return 0;
    if (!gl_common_frame_begin()) return 0;
    draw(ctx);
    gl_common_frame_end(now_ms);
    return 1;
}

/* ---- shared GLES2 boilerplate (ADR-0092 D3-1) --------------------------- */

static unsigned compile_shader(unsigned type, const char *src,
                               const char *tag) {
    unsigned sh = glCreateShader(type);
    if (!sh) return 0;
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    int ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetShaderInfoLog(sh, (int)sizeof log - 1, NULL, log);
        LOG_I("gl", "%s: %s shader: %s\n", tag ? tag : "scene",
              type == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

unsigned gl_common_link_program(const char *vs_src, const char *fs_src,
                                const char *tag) {
    if (!vs_src || !fs_src) return 0;
    unsigned vs = compile_shader(GL_VERTEX_SHADER, vs_src, tag);
    unsigned fs = compile_shader(GL_FRAGMENT_SHADER, fs_src, tag);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    unsigned prog = glCreateProgram();
    if (!prog) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    /* The program keeps its own copy once linked. */
    glDeleteShader(vs);
    glDeleteShader(fs);
    int ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetProgramInfoLog(prog, (int)sizeof log - 1, NULL, log);
        LOG_I("gl", "%s: link: %s\n", tag ? tag : "scene", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

unsigned gl_common_create_unit_quad_vbo(void) {
    /* pos.xy + uv.xy, two triangles as a strip: (0,0)..(1,1). */
    static const float quad[16] = {
        0.0f, 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f,
    };
    unsigned vbo = 0;
    glGenBuffers(1, &vbo);
    if (!vbo) return 0;
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (long)sizeof quad, quad, GL_STATIC_DRAW);
    return vbo;
}

void gl_common_ortho_rect(float m[16], float x, float y, float w, float h,
                          int scr_w, int scr_h) {
    if (!m || scr_w <= 0 || scr_h <= 0) return;
    memset(m, 0, 16 * sizeof(float));
    m[0] = 2.0f * w / (float)scr_w;
    m[5] = -2.0f * h / (float)scr_h;         /* GL origin is bottom-left */
    m[10] = 1.0f;
    m[15] = 1.0f;
    m[12] = 2.0f * x / (float)scr_w - 1.0f;
    m[13] = 1.0f - 2.0f * y / (float)scr_h;
}

void gl_common_upload_rgba(unsigned *tex, int *tex_w, int *tex_h, int w, int h,
                           const void *rgba, int linear) {
    if (!tex || !tex_w || !tex_h || w <= 0 || h <= 0) return;
    if (*tex == 0) {
        glGenTextures(1, tex);
        if (*tex == 0) return;
        glBindTexture(GL_TEXTURE_2D, *tex);
        int filter = linear ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, rgba);
        *tex_w = w;
        *tex_h = h;
        return;
    }
    if (!rgba) return;                       /* allocate-only already done */
    glBindTexture(GL_TEXTURE_2D, *tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (*tex_w != w || *tex_h != h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, rgba);
        *tex_w = w;
        *tex_h = h;
        return;
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
                    rgba);
}
