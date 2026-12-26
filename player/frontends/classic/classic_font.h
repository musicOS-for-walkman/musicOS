// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_font.h - FreeType UTF-8 + CJK glyph cache for musicos-ui-classic. */
#ifndef MUSICOS_CLASSIC_FONT_H
#define MUSICOS_CLASSIC_FONT_H

#include <stdint.h>

#include "classic_gfx.h"

typedef struct ClassicFont ClassicFont;

/* Open font file (falls back to system CJK/Latin candidates when path is NULL). */
ClassicFont *classic_font_open(const char *path);
void         classic_font_close(ClassicFont *f);

/* Toggle FreeType vector outline emboldening for subsequent measure/draw calls. */
void         classic_font_set_bold(ClassicFont *f, bool bold);

/* Measure UTF-8 string width at `px` pixel height. */
int  classic_font_measure(ClassicFont *f, int px, const char *utf8);

/* Draw single-line UTF-8 string clipped/ellipsized to `max_w` (0 = unlimited). */
void classic_font_draw(ClassicFont *f, ClassicCanvas *c, int x, int y,
                       int px, uint32_t col, const char *utf8, int max_w);

/* Draw right-aligned single-line UTF-8 string ending at `right_x`. */
void classic_font_draw_right(ClassicFont *f, ClassicCanvas *c, int right_x,
                             int y, int px, uint32_t col, const char *utf8);

/* Draw centered single-line UTF-8 string around `cx`. */
void classic_font_draw_center(ClassicFont *f, ClassicCanvas *c, int cx,
                              int y, int px, uint32_t col, const char *utf8);

/* Draw up to `max_lines` wrapped lines inside `max_w`; returns height drawn. */
int  classic_font_draw_wrap(ClassicFont *f, ClassicCanvas *c, int x, int y,
                            int px, int line_h, uint32_t col, const char *utf8,
                            int max_w, int max_lines);

#endif /* MUSICOS_CLASSIC_FONT_H */
