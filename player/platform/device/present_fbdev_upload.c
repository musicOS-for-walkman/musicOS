// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
/* present_fbdev_upload.c -- BGRA probe, partial upload & FBO readback. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "musicos_platform/present.h"
#include "../common/mp_log_internal.h"
#include "present_fbdev_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static unsigned g_update_tex;
static int g_update_tex_mode = -1;
static int g_bgra_mode = PRESENT_BGRA_AUTO;
static unsigned g_rb_fbo, g_rb_tex;
static int g_rb_w, g_rb_h;
static int g_upload_err_logged;
static unsigned char *g_swz;
static int g_swz_cap;
static unsigned char *g_pitch_tmp;
static int g_pitch_cap;

const char *present_bgra_mode_name(int mode) {
    switch (mode) {
    case PRESENT_BGRA_CPU: return "cpu";
    case PRESENT_BGRA_DIRECT: return "direct";
    case PRESENT_BGRA_SHADER: return "shader";
    default: return "auto";
    }
}

static int bgra_mode_from_name(const char *s) {
    if (!s) return -1;
    if (!strcmp(s, "auto")) return PRESENT_BGRA_AUTO;
    if (!strcmp(s, "cpu")) return PRESENT_BGRA_CPU;
    if (!strcmp(s, "direct")) return PRESENT_BGRA_DIRECT;
    if (!strcmp(s, "shader")) return PRESENT_BGRA_SHADER;
    return -1;
}

/* Probe the real driver instead of trusting ADR text or a blob string.  The
 * texture must be created with GL_BGRA_EXT as internalformat as well as upload
 * format; GL_RGBA storage with GL_BGRA upload is invalid in GLES2. */
static int probe_bgra_direct(void) {
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    if (!ext || !strstr(ext, "GL_EXT_texture_format_BGRA8888")) return 0;
    unsigned tex = 0;
    const unsigned char px[4] = { 0, 0, 255, 255 }; /* red in BGRA */
    while (glGetError() != 0) { }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_BGRA_EXT, 1, 1, 0,
                 GL_BGRA_EXT, GL_UNSIGNED_BYTE, px);
    int ok = glGetError() == 0;
    if (ok) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1,
                        GL_BGRA_EXT, GL_UNSIGNED_BYTE, px);
        ok = glGetError() == 0;
    }
    if (tex) glDeleteTextures(1, &tex);
    while (glGetError() != 0) { }
    return ok;
}

static void resolve_bgra_mode(void) {
    if (g_bgra_mode != PRESENT_BGRA_AUTO) return;
    g_bgra_mode = probe_bgra_direct() ? PRESENT_BGRA_DIRECT
                                      : PRESENT_BGRA_SHADER;
}

void present__upload_on_init(void) {
    g_update_tex = 0;
    g_update_tex_mode = -1;
    g_rb_fbo = g_rb_tex = 0;
    g_rb_w = g_rb_h = 0;
    g_upload_err_logged = 0;
    if (g_bgra_mode == PRESENT_BGRA_AUTO) {
        const char *env = getenv("MUSICOS_PRESENT_BGRA");
        int m = bgra_mode_from_name(env);
        if (m >= 0) g_bgra_mode = m;
    }
    resolve_bgra_mode();
    mp__log("present", "bgra=%s\n", present_bgra_mode_name(g_bgra_mode));
}

void present__upload_release_gl(void) {
    if (g_update_tex) {
        glDeleteTextures(1, &g_update_tex);
        g_update_tex = 0;
    }
    g_update_tex_mode = -1;
    if (g_rb_fbo) {
        glDeleteFramebuffers(1, &g_rb_fbo);
        g_rb_fbo = 0;
    }
    if (g_rb_tex) {
        glDeleteTextures(1, &g_rb_tex);
        g_rb_tex = 0;
    }
    g_rb_w = g_rb_h = 0;
}

void present__upload_close(void) {
    free(g_swz);
    g_swz = NULL;
    g_swz_cap = 0;
    free(g_pitch_tmp);
    g_pitch_tmp = NULL;
    g_pitch_cap = 0;
}

static unsigned tex_upload_format(void) {
    return g_bgra_mode == PRESENT_BGRA_DIRECT ? GL_BGRA_EXT : GL_RGBA;
}

static int tex_stores_bgra(void) {
    return g_bgra_mode != PRESENT_BGRA_CPU;
}

static void reset_update_tex(void) {
    if (g_update_tex) {
        glDeleteTextures(1, &g_update_tex);
        g_update_tex = 0;
    }
    g_update_tex_mode = -1;
}

static void log_gl_error(const char *what, unsigned e) {
    if (!g_upload_err_logged) {
        mp__log("present", "%s: GL error 0x%x\n", what, e);
        g_upload_err_logged = 1;
    }
}

static int ensure_update_tex(void) {
    if (g_bgra_mode == PRESENT_BGRA_AUTO) resolve_bgra_mode();
    if (g_update_tex && g_update_tex_mode == g_bgra_mode) return 0;
    reset_update_tex();

    unsigned fmt = tex_upload_format();
    while (glGetError() != 0) { }
    glGenTextures(1, &g_update_tex);
    glBindTexture(GL_TEXTURE_2D, g_update_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, (int)fmt, present__fb.w, present__fb.h,
                 0, fmt, GL_UNSIGNED_BYTE, NULL);
    unsigned e = (unsigned)glGetError();
    if (e) {
        log_gl_error("update texture alloc", e);
        reset_update_tex();
        return -1;
    }

    /* Start the persistent texture black so untouched pixels cannot retain
     * bootui/EGL garbage when the first frame only dirties a sub-rect. */
    size_t bytes = (size_t)present__fb.w * (size_t)present__fb.h * 4u;
    unsigned char *zero = (unsigned char *)calloc(1, bytes);
    if (!zero) {
        reset_update_tex();
        return -1;
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, present__fb.w, present__fb.h,
                    fmt, GL_UNSIGNED_BYTE, zero);
    free(zero);
    e = (unsigned)glGetError();
    if (e) {
        log_gl_error("update texture clear", e);
        reset_update_tex();
        return -1;
    }
    g_update_tex_mode = g_bgra_mode;
    return 0;
}

static uint32_t swap_rb_word(uint32_t v) {
    return (v & 0xFF00FF00u) | ((v & 0x00FF0000u) >> 16) |
           ((v & 0x000000FFu) << 16);
}

static unsigned char *swizzle_bgra(const void *pixels, int w, int h) {
    int need = w * h * 4;
    if (need > g_swz_cap) {
        free(g_swz);
        g_swz = (unsigned char *)malloc((size_t)need);
        g_swz_cap = g_swz ? need : 0;
    }
    if (!g_swz) return NULL;
    const uint32_t *src = (const uint32_t *)pixels;
    uint32_t *dst = (uint32_t *)g_swz;
    int n = w * h;
    for (int i = 0; i < n; i++) dst[i] = swap_rb_word(src[i]);
    return g_swz;
}

static void upload_storage(const void *pixels, int x, int y, int w, int h) {
    if (!pixels || w <= 0 || h <= 0) return;
    if (ensure_update_tex() != 0) return;
    unsigned fmt = tex_upload_format();
    glBindTexture(GL_TEXTURE_2D, g_update_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    double t0 = present__now_ms();
    glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, fmt,
                    GL_UNSIGNED_BYTE, pixels);
    present_t_tex = present__now_ms() - t0;
    present_t_upload = present_t_swz + present_t_tex;
    unsigned e = (unsigned)glGetError();
    if (e) log_gl_error("update upload", e);
}

static void upload_rect_convert(const void *pixels, int x, int y, int w, int h,
                                unsigned src_fmt) {
    if (!pixels || w <= 0 || h <= 0) return;
    present_t_swz = 0;
    int src_bgra = (src_fmt == GL_BGRA_EXT);
    if (src_bgra != tex_stores_bgra()) {
        double t0 = present__now_ms();
        unsigned char *swz = swizzle_bgra(pixels, w, h);
        present_t_swz = present__now_ms() - t0;
        if (!swz) return;
        pixels = swz;
    }
    upload_storage(pixels, x, y, w, h);
}

void present_upload_rect(const void *pixels, int x, int y, int w, int h) {
    upload_rect_convert(pixels, x, y, w, h, GL_RGBA);
}

void present_upload_rect_bgra(const void *pixels, int x, int y, int w, int h) {
    upload_rect_convert(pixels, x, y, w, h, GL_BGRA_EXT);
}

static void upload_rect_pitch_convert(const void *pixels, int pitch,
                                      int x, int y, int w, int h,
                                      unsigned src_fmt) {
    if (!pixels || w <= 0 || h <= 0) return;
    int need = w * h * 4;
    if (need > g_pitch_cap) {
        free(g_pitch_tmp);
        g_pitch_tmp = (unsigned char *)malloc((size_t)need);
        g_pitch_cap = g_pitch_tmp ? need : 0;
    }
    if (!g_pitch_tmp) return;

    const unsigned char *src = (const unsigned char *)pixels;
    int need_swap = ((src_fmt == GL_BGRA_EXT) != tex_stores_bgra());
    double t0 = present__now_ms();
    for (int row = 0; row < h; row++) {
        const uint32_t *s = (const uint32_t *)(src + (size_t)row * pitch);
        uint32_t *d = (uint32_t *)(g_pitch_tmp + (size_t)row * w * 4);
        if (need_swap) {
            for (int col = 0; col < w; col++) d[col] = swap_rb_word(s[col]);
        } else {
            memcpy(d, s, (size_t)w * 4);
        }
    }
    present_t_swz = present__now_ms() - t0;
    upload_storage(g_pitch_tmp, x, y, w, h);
}

void present_upload_rect_pitch(const void *pixels, int pitch,
                               int x, int y, int w, int h) {
    upload_rect_pitch_convert(pixels, pitch, x, y, w, h, GL_RGBA);
}

void present_upload_rect_bgra_pitch(const void *pixels, int pitch,
                                    int x, int y, int w, int h) {
    upload_rect_pitch_convert(pixels, pitch, x, y, w, h, GL_BGRA_EXT);
}

void present_set_bgra_mode(int mode) {
    if (mode < PRESENT_BGRA_AUTO || mode > PRESENT_BGRA_SHADER) return;
    g_bgra_mode = mode;
    if (present__fb.ctx && g_bgra_mode == PRESENT_BGRA_AUTO)
        resolve_bgra_mode();
    if (present__fb.ctx) reset_update_tex();
}

int present_get_bgra_mode(void) { return g_bgra_mode; }

void present_reset_texture(void) {
    if (present__fb.ctx) reset_update_tex();
}

static void present_draw_texture(void) {
    static const float verts[] = {
        -1.f,  1.f, 0.f, 0.f,
         1.f,  1.f, 1.f, 0.f,
        -1.f, -1.f, 0.f, 1.f,
         1.f, -1.f, 1.f, 1.f,
    };
    if (ensure_update_tex() != 0) return;
    /* Always reset array-buffer binding and state after a GPU scene hands
     * control back to the software blit path. */
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(present__fb.prog);
    if (present__fb.swap_loc >= 0)
        glUniform1i(present__fb.swap_loc,
                    g_bgra_mode == PRESENT_BGRA_SHADER ? 1 : 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_update_tex);
    glEnableVertexAttribArray(present__fb.pos);
    glEnableVertexAttribArray(present__fb.texloc);
    glVertexAttribPointer(present__fb.pos, 2, GL_FLOAT, 0, 16, verts);
    glVertexAttribPointer(present__fb.texloc, 2, GL_FLOAT, 0, 16, verts + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void present_commit(void) {
    double t0 = present__now_ms();
    present_draw_texture();
    glFinish();
    double t1 = present__now_ms();
    unsigned e = (unsigned)glGetError();
    if (e) log_gl_error("commit draw", e);
    eglSwapBuffers(present__fb.dpy, present__fb.surf);
    double t2 = present__now_ms();
    present_t_draw = t1 - t0;
    present_t_swap = t2 - t1;

    static int frames = 0;
    static double t_start = 0, t_last = 0, t_acc = 0;
    double tn = present__now_ms();
    if (!t_start) { t_start = tn; t_last = tn; }
    frames++;
    t_acc += tn - t0;
    if (present__stats_enabled() && tn - t_last > 5000.0) {
        mp__log("present", "%.1f fps (partial), avg commit %.2f ms\n",
                frames * 1000.0 / (tn - t_start), t_acc / frames);
        t_last = tn;
    }
}

/* Render the persistent update texture into an offscreen RGBA FBO and read it
 * back (GL bottom-up row order).  Used by --present-selftest. */
int present_readback_rgba(void *out, int w, int h) {
    if (!out || w <= 0 || h <= 0 || !g_update_tex) return -1;
    if (!g_rb_fbo || g_rb_w != w || g_rb_h != h) {
        if (g_rb_fbo) { glDeleteFramebuffers(1, &g_rb_fbo); g_rb_fbo = 0; }
        if (g_rb_tex) { glDeleteTextures(1, &g_rb_tex); g_rb_tex = 0; }
        while (glGetError() != 0) { }
        glGenTextures(1, &g_rb_tex);
        glBindTexture(GL_TEXTURE_2D, g_rb_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, NULL);
        glGenFramebuffers(1, &g_rb_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_rb_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, g_rb_tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) !=
                GL_FRAMEBUFFER_COMPLETE || glGetError() != 0) {
            if (g_rb_fbo) { glDeleteFramebuffers(1, &g_rb_fbo); g_rb_fbo = 0; }
            if (g_rb_tex) { glDeleteTextures(1, &g_rb_tex); g_rb_tex = 0; }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            return -1;
        }
        g_rb_w = w;
        g_rb_h = h;
    }

    static const float verts[] = {
        -1.f,  1.f, 0.f, 0.f,
         1.f,  1.f, 1.f, 0.f,
        -1.f, -1.f, 0.f, 1.f,
         1.f, -1.f, 1.f, 1.f,
    };
    glBindFramebuffer(GL_FRAMEBUFFER, g_rb_fbo);
    glViewport(0, 0, w, h);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(present__fb.prog);
    if (present__fb.swap_loc >= 0)
        glUniform1i(present__fb.swap_loc,
                    g_bgra_mode == PRESENT_BGRA_SHADER ? 1 : 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_update_tex);
    glEnableVertexAttribArray(present__fb.pos);
    glEnableVertexAttribArray(present__fb.texloc);
    glVertexAttribPointer(present__fb.pos, 2, GL_FLOAT, 0, 16, verts);
    glVertexAttribPointer(present__fb.texloc, 2, GL_FLOAT, 0, 16, verts + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFinish();
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
    unsigned e = (unsigned)glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, present__fb.w, present__fb.h);
    if (e) {
        log_gl_error("readback", e);
        return -1;
    }
    return 0;
}
