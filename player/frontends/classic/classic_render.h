// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_render.h - 245-PPI Classic LCD rasterizer & casing baker. */
#ifndef MUSICOS_CLASSIC_RENDER_H
#define MUSICOS_CLASSIC_RENDER_H

#include <stdbool.h>
#include <stdint.h>

#include "classic_app.h"

/* Pre-bake metallic casing, recessed LCD bezel, Click Wheel, and FreeType
 * "MENU" legend into app->body_bg (called once per theme / GL context). */
void classic_render_bake_body(ClassicApp *app);

/* Rasterize the 460x368 LCD viewport into app->lcd_buf (0,0..W,H local). */
void classic_render_lcd(ClassicApp *app, uint32_t now_ms);

/* Software fallback composer when GLES2 is unavailable; returns true if an
 * animation needs continuous frames. */
bool classic_render_frame_sw(ClassicApp *app, uint32_t now_ms);

#endif /* MUSICOS_CLASSIC_RENDER_H */
