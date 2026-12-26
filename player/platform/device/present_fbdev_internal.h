// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
#ifndef MUSICOS_PLATFORM_PRESENT_FBDEV_INTERNAL_H
#define MUSICOS_PLATFORM_PRESENT_FBDEV_INTERNAL_H

#include "present_fbdev_gl.h"

typedef struct PresentFbdevState {
    EGLDisplay dpy;
    EGLSurface surf;
    EGLContext ctx;
    unsigned   prog;
    unsigned   tex;
    int        w;
    int        h;
    int        pos;
    int        texloc;
    int        sampler;
    int        swap_loc;
    int        ctx_current;
    int        rot;
    unsigned   gpu_frames;
    unsigned   ctx_gen;
} PresentFbdevState;

extern PresentFbdevState present__fb;

double present__now_ms(void);
int    present__stats_enabled(void);

void   present__upload_on_init(void);
void   present__upload_release_gl(void);
void   present__upload_close(void);

#endif /* MUSICOS_PLATFORM_PRESENT_FBDEV_INTERNAL_H */
