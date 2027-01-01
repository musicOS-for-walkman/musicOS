// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
/* present_fbdev.c -- EGL fbdev presenter for NW-ZX300A / NW-WM1A (Mali-450) */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "musicos_platform/present.h"
#include "../common/mp_log_internal.h"
#include "present_fbdev_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

double present_t_upload, present_t_draw, present_t_swap;
double present_t_swz, present_t_tex;

PresentFbdevState present__fb = {
    NULL, NULL, NULL, 0, 0, 0, 0, -1, -1, -1, -1, 0, 0, 0, 0
};

/* Frame statistics are diagnostics.  In a release build they printed to stderr
 * every 5 s, and stderr redirected into a log file on VFAT /contents caused a
 * continuous write on a non-journaled filesystem (2026-11-24 review SYS-04).
 * Opt in with MUSICOS_DEBUG or PRESENT_STATS=1 when measuring frames. */
int present__stats_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        const char *env = getenv("PRESENT_STATS");
#ifdef MUSICOS_DEBUG
        cached = 1;
#else
        cached = (env && env[0] == '1') ? 1 : 0;
#endif
        (void)env;
    }
    return cached;
}

double present__now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

void present_set_rotate(int r) { present__fb.rot = r; }
int  present_get_rotate(void) { return present__fb.rot; }

static const char *const k_vs =
    "attribute vec2 pos; attribute vec2 tex; varying vec2 v;\n"
    "void main(){ v = tex; gl_Position = vec4(pos, 0.0, 1.0); }\n";

static const char *const k_fs =
    "precision mediump float; varying vec2 v; uniform sampler2D s;\n"
    "uniform int swap_rb;\n"
    "void main(){ vec4 c = texture2D(s, v);\n"
    "  gl_FragColor = swap_rb != 0 ? c.bgra : c; }\n";

static unsigned compile_shader(unsigned type, const char *src) {
    unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    int ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        mp__log("present", "shader compile failed\n");
        exit(1);
    }
    return s;
}

static void release_gl(void) {
    if (!present__fb.dpy) return;
    if (present__fb.prog) {
        glDeleteProgram(present__fb.prog);
        present__fb.prog = 0;
    }
    if (present__fb.tex) {
        glDeleteTextures(1, &present__fb.tex);
        present__fb.tex = 0;
    }
    present__upload_release_gl();
    eglMakeCurrent(present__fb.dpy, 0, 0, 0);
    present__fb.ctx_current = 0;
    eglTerminate(present__fb.dpy);
    present__fb.dpy = NULL;
    present__fb.surf = NULL;
    present__fb.ctx = NULL;
}

int present_init(int w, int h) {
    present__fb.w = w;
    present__fb.h = h;
    /* Do not leave objects from a previous half-initialised attempt behind:
     * present_resume() used to see a non-NULL dpy and report success even
     * when surface/context creation had failed. */
    if (present__fb.dpy) release_gl();

    present__fb.dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!present__fb.dpy) {
        mp__log("present", "eglGetDisplay failed\n");
        return -1;
    }
    EGLint maj = 0, min = 0;
    if (!eglInitialize(present__fb.dpy, &maj, &min)) {
        mp__log("present", "eglInitialize 0x%x\n", eglGetError());
        present__fb.dpy = NULL;
        return -1;
    }

    EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint n = 0;
    if (!eglChooseConfig(present__fb.dpy, cfg_attr, &cfg, 1, &n) || n < 1) {
        mp__log("present", "eglChooseConfig 0x%x\n", eglGetError());
        release_gl();
        return -1;
    }

    static struct fbdev_window win;
    win.width = (unsigned short)w;
    win.height = (unsigned short)h;
    present__fb.surf = eglCreateWindowSurface(
        present__fb.dpy, cfg, (EGLNativeWindowType)&win, NULL);
    if (!present__fb.surf) {
        mp__log("present", "eglCreateWindowSurface 0x%x\n", eglGetError());
        release_gl();
        return -1;
    }

    EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    present__fb.ctx = eglCreateContext(present__fb.dpy, cfg, 0, ctx_attr);
    if (!present__fb.ctx) {
        mp__log("present", "eglCreateContext 0x%x\n", eglGetError());
        release_gl();
        return -1;
    }
    present__fb.ctx_gen++;
    if (!eglMakeCurrent(present__fb.dpy, present__fb.surf, present__fb.surf,
                        present__fb.ctx)) {
        mp__log("present", "eglMakeCurrent 0x%x\n", eglGetError());
        release_gl();
        return -1;
    }
    present__fb.ctx_current = 1;

    unsigned vs = compile_shader(GL_VERTEX_SHADER, k_vs);
    unsigned fs = compile_shader(GL_FRAGMENT_SHADER, k_fs);
    present__fb.prog = glCreateProgram();
    glAttachShader(present__fb.prog, vs);
    glAttachShader(present__fb.prog, fs);
    glLinkProgram(present__fb.prog);
    glUseProgram(present__fb.prog);
    present__fb.pos = glGetAttribLocation(present__fb.prog, "pos");
    present__fb.texloc = glGetAttribLocation(present__fb.prog, "tex");
    present__fb.sampler = glGetUniformLocation(present__fb.prog, "s");
    present__fb.swap_loc = glGetUniformLocation(present__fb.prog, "swap_rb");

    glGenTextures(1, &present__fb.tex);
    glBindTexture(GL_TEXTURE_2D, present__fb.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);

    glViewport(0, 0, w, h);
    glUniform1i(present__fb.sampler, 0);
    if (present__fb.swap_loc >= 0) glUniform1i(present__fb.swap_loc, 0);

    present__upload_on_init();
    return 0;
}

void present_frame(const void *pixels) {
    static const float verts[] = {
        -1.f,  1.f, 0.f, 0.f,   /* top-left    */
         1.f,  1.f, 1.f, 0.f,   /* top-right   */
        -1.f, -1.f, 0.f, 1.f,   /* bottom-left */
         1.f, -1.f, 1.f, 1.f,   /* bottom-right*/
    };
    double t0 = present__now_ms();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, present__fb.tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, present__fb.w, present__fb.h,
                    GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    double t1 = present__now_ms();
    glUseProgram(present__fb.prog);
    if (present__fb.swap_loc >= 0) glUniform1i(present__fb.swap_loc, 0);
    glEnableVertexAttribArray(present__fb.pos);
    glEnableVertexAttribArray(present__fb.texloc);
    glVertexAttribPointer(present__fb.pos, 2, GL_FLOAT, 0, 16, verts);
    glVertexAttribPointer(present__fb.texloc, 2, GL_FLOAT, 0, 16, verts + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFinish();
    double t2 = present__now_ms();
    eglSwapBuffers(present__fb.dpy, present__fb.surf);
    double t3 = present__now_ms();
    present_t_upload = t1 - t0;
    present_t_draw = t2 - t1;
    present_t_swap = t3 - t2;
}

/* Draw a source bitmap scaled into a destination rect of the panel. */
void present_frame_rect(const void *pixels, int sw, int sh,
                        int dx, int dy, int dw, int dh) {
    double t_frame0 = present__now_ms();
    static int tw = 0, th = 0;
    if (sw != tw || sh != th) {
        if (tw) {
            unsigned old = present__fb.tex;
            glDeleteTextures(1, &old);
        }
        glGenTextures(1, &present__fb.tex);
        glBindTexture(GL_TEXTURE_2D, present__fb.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, sw, sh, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, NULL);
        tw = sw;
        th = sh;
    }
    float x0 = (float)dx / (float)present__fb.w * 2.0f - 1.0f;
    float x1 = (float)(dx + dw) / (float)present__fb.w * 2.0f - 1.0f;
    float y0 = 1.0f - (float)dy / (float)present__fb.h * 2.0f;
    float y1 = 1.0f - (float)(dy + dh) / (float)present__fb.h * 2.0f;
    float verts[16];
    if (!present__fb.rot) {
        const float v0[] = { x0, y0, 0.f, 0.f,  x1, y0, 1.f, 0.f,
                             x0, y1, 0.f, 1.f,  x1, y1, 1.f, 1.f };
        memcpy(verts, v0, sizeof(verts));
    } else {
        /* Rotate image 90 deg clockwise. */
        const float v0[] = { x0, y0, 0.f, 1.f,  x1, y0, 0.f, 0.f,
                             x0, y1, 1.f, 1.f,  x1, y1, 1.f, 0.f };
        memcpy(verts, v0, sizeof(verts));
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, present__fb.tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sw, sh, GL_RGBA,
                    GL_UNSIGNED_BYTE, pixels);
    glUseProgram(present__fb.prog);
    if (present__fb.swap_loc >= 0) glUniform1i(present__fb.swap_loc, 0);
    glEnableVertexAttribArray(present__fb.pos);
    glEnableVertexAttribArray(present__fb.texloc);
    glVertexAttribPointer(present__fb.pos, 2, GL_FLOAT, 0, 16, verts);
    glVertexAttribPointer(present__fb.texloc, 2, GL_FLOAT, 0, 16, verts + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFinish();
    eglSwapBuffers(present__fb.dpy, present__fb.surf);

    static int frames = 0;
    static double t_start = 0, t_last = 0, t_acc = 0;
    double tn = present__now_ms();
    if (!t_start) { t_start = tn; t_last = tn; }
    frames++;
    t_acc += (tn - t_frame0);
    if (present__stats_enabled() && tn - t_last > 5000.0) {
        mp__log("present", "%.1f fps, avg present %.2f ms\n",
                frames * 1000.0 / (tn - t_start), t_acc / frames);
        t_last = tn;
    }
}

void present_swap(void) {
    if (present__fb.dpy && present__fb.surf)
        eglSwapBuffers(present__fb.dpy, present__fb.surf);
}

int present_gpu_available(void) {
    return (present__fb.dpy && present__fb.surf && present__fb.ctx) ? 1 : 0;
}

int present_gpu_begin(void) {
    if (!present__fb.dpy || !present__fb.surf || !present__fb.ctx)
        return -1;
    /* On this Mali/fbdev stack eglMakeCurrent() costs 7-10 ms inside the
     * 16.7 ms frame.  Scenes never switch contexts, so make it current only
     * after init/resume. */
    if (!present__fb.ctx_current) {
        if (!eglMakeCurrent(present__fb.dpy, present__fb.surf,
                            present__fb.surf, present__fb.ctx))
            return -1;
        present__fb.ctx_current = 1;
    }
    glViewport(0, 0, present__fb.w, present__fb.h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    return 0;
}

unsigned present_gpu_frames(void) { return present__fb.gpu_frames; }
unsigned present_context_gen(void) { return present__fb.ctx_gen; }

/* The device dumps /dev/graphics/fb0 through fb_capture; a GL readback would
 * need a second context and is not part of the product path. */
int present_gpu_readback_bgra(void *dst, int w, int h) {
    (void)dst;
    (void)w;
    (void)h;
    return -1;
}

void present_gpu_end(void) {
    /* Finish GPU rendering before eglSwapBuffers() so Mali's backbuffer is
     * complete before FBIOPAN_DISPLAY hands it to MTKFB OVL->WDMA (matching
     * present_frame() / present_commit()).  Do not call MTKFB_VSYNC_IOCTL
     * before swap: in DSI VDO mode FBIOPAN_DISPLAY already synchronizes to
     * the hardware target-line/VSYNC cadence, so an extra VSYNC wait before
     * swap misses the target line and halves the frame rate to 30 fps. */
    double t0 = present__now_ms();
    glFinish();
    double t1 = present__now_ms();
    eglSwapBuffers(present__fb.dpy, present__fb.surf);
    double t2 = present__now_ms();
    present_t_draw = t1 - t0;
    present_t_swap = t2 - t1;
    present__fb.gpu_frames++;
}

void present_close(void) {
    release_gl();
    present__upload_close();
}

/* Vendor MTKFB display ioctls (local drivers/misc/mediatek/video/mtkfb.h):
 * POWERON/POWEROFF are _IO('O',12) and _IO('O',13).  mtkfb_pm_suspend() is
 * empty, so screen-off and mem suspend power the panel/DSI down explicitly. */
#define MTKFB_POWERON  _IO('O', 12)
#define MTKFB_POWEROFF _IO('O', 13)

static int panel_power(int on) {
    int fd = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        mp__log("present", "panel %s: open fb0: %s\n",
                on ? "on" : "off", strerror(errno));
        return -1;
    }
    int rc = ioctl(fd, on ? MTKFB_POWERON : MTKFB_POWEROFF, 0);
    int err = errno;
    close(fd);
    if (rc != 0)
        mp__log("present", "panel %s: ioctl: %s\n",
                on ? "on" : "off", strerror(err));
    else
        mp__log("present", "panel %s\n", on ? "on" : "off");
    return rc;
}

int present_panel_off(void) { return panel_power(0); }
int present_panel_on(void) { return panel_power(1); }

void present_suspend(void) {
    mp__log("present", "suspend: release_gl begin\n");
    release_gl();
    mp__log("present", "suspend: release_gl end\n");
    int rc = panel_power(0);
    mp__log("present", "suspend: panel off rc=%d\n", rc);
}

int present_reinit(void) {
    return present_init(present__fb.w, present__fb.h);
}

int present_resume(void) {
    if (present__fb.dpy && present__fb.surf && present__fb.ctx) return 0;
    if (present__fb.dpy) release_gl();
    (void)panel_power(1);
    return present_init(present__fb.w, present__fb.h);
}
