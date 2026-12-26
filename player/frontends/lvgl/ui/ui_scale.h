/* ui_scale.h - 1x / 2x UI rendering (WEB-11).
 *
 * The player is laid out in design units whose size comes from the panel
 * profile (ui/ui_geometry.h): 480x800 for the NW-ZX300A, 480x854 for the
 * NW-WM1A.  On a DPR>=2 browser (and on the wasm build in general) we want the
 * whole UI rendered at 2x so text and hairlines stay sharp instead of being
 * stretched by the presenter.
 *
 * Rather than touch ~2000 call sites, the scale is applied by re-declaring the
 * LVGL geometry entry points as macros that pass their pixel arguments through
 * ui_sz().  Every source file gets this header via `-include ui/ui_scale.h`,
 * and LVGL itself is compiled without it, so the library is unaffected.
 *
 * Only integer factors are supported (1 or 2): a fractional factor would put
 * widgets on half pixels and the freetype fonts would be resampled anyway.
 */
#ifndef PLAYER_UI_SCALE_H
#define PLAYER_UI_SCALE_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_geometry.h"

/* Design-unit screen, and the factor the UI is rendered at.  Kept as aliases
 * so the display buffer and the page layout can never disagree about the
 * panel height. */
#define UI_DESIGN_W UI_SCREEN_W
#define UI_DESIGN_H UI_SCREEN_H
#define UI_SCALE_MAX 2

/* 1 or 2, set once before the display is created. */
int ui_scale(void);
void ui_scale_set(int factor);

/* Scale a design-unit pixel value.  Sentinel values (LV_SIZE_CONTENT,
 * LV_PCT(), LV_RADIUS_CIRCLE, ...) live far outside the design range and are
 * passed through untouched. */
static inline int ui_sz(int v) {
    /* LVGL encodes LV_SIZE_CONTENT/LV_PCT()/negative pixels in the top two
     * bits (LV_COORD_TYPE_*), not by magnitude.  A plain list coordinate can
     * legitimately exceed 4096 (e.g. 100 rows x 92 px at 2x); the old
     * magnitude check left half the list unscaled and produced overlapping
     * rows.  Keep only genuine sentinels untouched. */
    if (v == LV_COORD_MAX || v == LV_COORD_MIN || LV_COORD_IS_SPEC(v))
        return v;
    return v * ui_scale();
}

/* The inverse: LVGL reports geometry in display units, while page code thinks
 * in design units.  Convert before comparing with design constants or before
 * feeding the value back into a scaled setter. */
static inline int ui_un(int v) { return v / ui_scale(); }

#endif /* PLAYER_UI_SCALE_H */

/* The macro layer is opt-in: only the player's own translation units define
 * UI_SCALE_MACROS before including the theme/widget headers.  Keeping it out
 * of this header's guard lets a file include it early and still get the
 * macros through the build's `-include`. */
#ifdef UI_SCALE_APPLY
#undef UI_SCALE_APPLY

#define lv_obj_set_size(o, w, h)        lv_obj_set_size((o), ui_sz(w), ui_sz(h))
#define lv_obj_set_width(o, w)          lv_obj_set_width((o), ui_sz(w))
#define lv_obj_set_height(o, h)         lv_obj_set_height((o), ui_sz(h))
#define lv_obj_set_x(o, x)              lv_obj_set_x((o), ui_sz(x))
#define lv_obj_set_y(o, y)              lv_obj_set_y((o), ui_sz(y))
#define lv_obj_set_pos(o, x, y)         lv_obj_set_pos((o), ui_sz(x), ui_sz(y))
#define lv_obj_align(o, a, x, y)        lv_obj_align((o), (a), ui_sz(x), ui_sz(y))
#define lv_obj_align_to(o, base, a, x, y) \
        lv_obj_align_to((o), (base), (a), ui_sz(x), ui_sz(y))

#define lv_obj_set_style_pad_all(o, v, s)    lv_obj_set_style_pad_all((o), ui_sz(v), (s))
#define lv_obj_set_style_pad_left(o, v, s)   lv_obj_set_style_pad_left((o), ui_sz(v), (s))
#define lv_obj_set_style_pad_right(o, v, s)  lv_obj_set_style_pad_right((o), ui_sz(v), (s))
#define lv_obj_set_style_pad_top(o, v, s)    lv_obj_set_style_pad_top((o), ui_sz(v), (s))
#define lv_obj_set_style_pad_bottom(o, v, s) lv_obj_set_style_pad_bottom((o), ui_sz(v), (s))
#define lv_obj_set_style_pad_row(o, v, s)    lv_obj_set_style_pad_row((o), ui_sz(v), (s))
#define lv_obj_set_style_pad_column(o, v, s) lv_obj_set_style_pad_column((o), ui_sz(v), (s))
#define lv_obj_set_style_margin_all(o, v, s) lv_obj_set_style_margin_all((o), ui_sz(v), (s))
#define lv_obj_set_style_margin_left(o, v, s) lv_obj_set_style_margin_left((o), ui_sz(v), (s))
#define lv_obj_set_style_margin_right(o, v, s) lv_obj_set_style_margin_right((o), ui_sz(v), (s))
#define lv_obj_set_style_margin_top(o, v, s) lv_obj_set_style_margin_top((o), ui_sz(v), (s))
#define lv_obj_set_style_margin_bottom(o, v, s) lv_obj_set_style_margin_bottom((o), ui_sz(v), (s))
#define lv_obj_set_style_radius(o, v, s)      lv_obj_set_style_radius((o), ui_sz(v), (s))
#define lv_obj_set_style_border_width(o, v, s) lv_obj_set_style_border_width((o), ui_sz(v), (s))
#define lv_obj_set_style_outline_width(o, v, s) lv_obj_set_style_outline_width((o), ui_sz(v), (s))
#define lv_obj_set_style_outline_pad(o, v, s) lv_obj_set_style_outline_pad((o), ui_sz(v), (s))
#define lv_obj_set_style_shadow_width(o, v, s) lv_obj_set_style_shadow_width((o), ui_sz(v), (s))
#define lv_obj_set_style_shadow_offset_x(o, v, s) lv_obj_set_style_shadow_offset_x((o), ui_sz(v), (s))
#define lv_obj_set_style_shadow_offset_y(o, v, s) lv_obj_set_style_shadow_offset_y((o), ui_sz(v), (s))
#define lv_obj_set_style_line_width(o, v, s)  lv_obj_set_style_line_width((o), ui_sz(v), (s))
#define lv_obj_set_style_arc_width(o, v, s)   lv_obj_set_style_arc_width((o), ui_sz(v), (s))
#define lv_obj_set_style_translate_x(o, v, s) lv_obj_set_style_translate_x((o), ui_sz(v), (s))
#define lv_obj_set_style_translate_y(o, v, s) lv_obj_set_style_translate_y((o), ui_sz(v), (s))
#define lv_obj_set_style_min_width(o, v, s)   lv_obj_set_style_min_width((o), ui_sz(v), (s))
#define lv_obj_set_style_max_width(o, v, s)   lv_obj_set_style_max_width((o), ui_sz(v), (s))
#define lv_obj_set_style_min_height(o, v, s)  lv_obj_set_style_min_height((o), ui_sz(v), (s))
#define lv_obj_set_style_max_height(o, v, s)  lv_obj_set_style_max_height((o), ui_sz(v), (s))
#define lv_obj_set_style_text_line_space(o, v, s) lv_obj_set_style_text_line_space((o), ui_sz(v), (s))
#define lv_obj_set_style_text_letter_space(o, v, s) lv_obj_set_style_text_letter_space((o), ui_sz(v), (s))

#endif /* UI_SCALE_APPLY */
