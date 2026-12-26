// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_gpu.h - Mali-450 / desktop GLES2 hardware compositor for
 * musicos-ui-classic (zero LVGL, zero per-frame full-screen CPU copies). */
#ifndef MUSICOS_CLASSIC_GPU_H
#define MUSICOS_CLASSIC_GPU_H

#include <stdbool.h>
#include <stdint.h>

#include "classic_app.h"

typedef struct ClassicGpu ClassicGpu;

ClassicGpu *classic_gpu_create(void);
void        classic_gpu_destroy(ClassicGpu *g);

/* Present one frame via Mali-450 / SDL3 GLES2 (`present_gpu_begin/end`).
 * Uploads `tex_body` only when `app->body_dirty` and `tex_lcd` only when
 * `app->dirty`; executes 60 fps slide animations and Click Wheel radial glow
 * purely on the GPU.  Returns true when the GPU path drew the frame. */
bool classic_gpu_present(ClassicGpu *g, ClassicApp *app, uint32_t now_ms,
                         bool *anim_more_out);

#endif /* MUSICOS_CLASSIC_GPU_H */
