/* ui_theme.h - the only place musicOS player colours, home breakpoints and
 * font tokens are declared.  The panel size itself lives in
 * ../panel_geometry.h (480x800 / 480x854 build profile, ADR-0062).
 *
 * Every page (ui.c, settings.c, browser.c, usbdac.c, power_ui.c) used to carry
 * its own copy of the palette and of the 480x800 geometry.  The copies drifted:
 * `C_HOVER` was 0x242527 in four files and 0x2a2b2e in power_ui.c, and the same
 * 480 was spelled SCREEN_W / S_W / B_W / U_W / D_W / W / UI_W depending on the
 * file.  See docs/player-module-split.md appendix A.
 *
 * The palette now has two tables (dark and light) behind the same token
 * names.  Every colour has two spellings:
 *
 *   C_X       lv_color_t, for LVGL style setters;
 *   C_X_RGB   0xRRGGBB, for the software canvases (visualizer/canvas.h) and
 *             the GL row renderers, which draw into an integer surface.
 *
 * Both read the active table at call time, so a page file never carries a
 * hex value and the GPU copies cannot drift from the LVGL rows.  There is no
 * "black" in a page file: the backdrop is C_BG, a modal scrim is C_SCRIM,
 * a gauge shell is C_BATTERY_LINE, and the GPU scenes clear through
 * ui_theme_clear_gl().
 *
 * Rules:
 *   - a new colour or size is added HERE, never in a page file;
 *   - page files keep no `#define C_*` / `#define *_W` of their own;
 *   - names describe the role, not the value (UI_C_LINE_2, not UI_C_0x28292c).
 *
 * The palette is the LVGL 9 root screen (480x800 ZX300A / 480x854 WM1A).
 */
#ifndef PLAYER_UI_THEME_H
#define PLAYER_UI_THEME_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_geometry.h"

/* ------------------------------------------------------------------ */
/* screen geometry                                                     */
/* ------------------------------------------------------------------ */
/* UI_SCREEN_W/H, UI_STATUS_H, UI_CONTENT_H, UI_HEADER_H and UI_BODY_H are
 * defined in ui/ui_geometry.h.  The defaults are the 480x800 NW-ZX300A; the
 * 480x854 NW-WM1A build sets MUSICOS_PANEL_H=854 (make DEVICE=wm1a). */

/* Home pull breakpoints.  compact is anchored under the player block; the
 * expanded sheet is 40 px above the bottom of the content area; mini puts the
 * menu directly under the 48 px mini row.  The compact layer owns everything
 * down to a 16 px bottom margin, so the taller WM1A panel gets the extra
 * space instead of a black band. */
#define UI_QUICK_TOP_COMPACT  366
#define UI_QUICK_TOP_MINI     64
#define UI_QUICK_TOP_EXPANDED UI_FROM_BOTTOM(40)
#define UI_QUICK_H_COMPACT    (UI_CONTENT_H - UI_QUICK_TOP_COMPACT - 16)
#define UI_QUICK_H_MINI       (UI_CONTENT_H - UI_QUICK_TOP_MINI)
#define UI_QUICK_SPAN_EXPANDED (UI_QUICK_TOP_EXPANDED - UI_QUICK_TOP_COMPACT)
#define UI_QUICK_SPAN_MINI     (UI_QUICK_TOP_COMPACT - UI_QUICK_TOP_MINI)

/* Round buttons (back / close / transport) and the close button's x. */
#define UI_HIT        48
#define UI_CLOSE_X    420

/* ------------------------------------------------------------------ */
/* palette                                                             */
/* ------------------------------------------------------------------ */

/* Colour roles.  The order is ABI only for ui_theme.c's designated
 * initialisers; callers always use the names. */
typedef enum {
    UI_C_BG = 0,          /* page background            */
    UI_C_TEXT,            /* primary text               */
    UI_C_STRONG,          /* emphasised text            */
    UI_C_MUTED,           /* secondary text             */
    UI_C_DIM,             /* tertiary / disabled        */
    UI_C_PASSED,          /* already-played rows        */
    UI_C_ACCENT,          /* selection / playing        */
    UI_C_ACCENT_ROW,      /* queue current-row marker   */
    UI_C_WARN,            /* error / destructive        */
    UI_C_LINE,            /* card and divider edge      */
    UI_C_LINE_SOFT,       /* row separator              */
    UI_C_TRACK,           /* slider / bar track         */
    UI_C_ELEV,            /* raised card surface        */
    UI_C_HOVER,           /* pressed / hover state      */
    UI_C_CHEVRON,         /* row trailing arrow         */
    UI_C_PRESS,           /* accent pressed overlay     */
    UI_C_ACCENT_HI,       /* accent button, pressed     */
    UI_C_SCRIM,           /* modal backdrop             */
    UI_C_DIVIDER,         /* quick-menu grip line       */
    UI_C_BATTERY_FILL,    /* status-bar gauge fill      */
    UI_C_BATTERY_LINE,    /* status-bar gauge shell     */
    UI_C_PANEL,           /* EQ frequency/band card     */
    UI_C_PANEL_DEEP,      /* Q37 inspector inset        */
    UI_C_GRID,            /* curve grid line            */
    UI_C_GRID_SOFT,       /* curve frequency grid       */
    UI_C_ACCENT_EDGE,     /* selected card edge         */
    UI_C_SCOPE_R,         /* right scope trace          */
    UI_C_TAPE_SHELL,      /* cassette shell             */
    UI_C_TAPE_PAPER,      /* cassette label paper       */
    UI_C_TAPE_INK,        /* cassette label ink         */
    UI_C_TAPE_RIBBON,     /* cassette tape ribbon       */
    UI_C_ART_BG,          /* album-art / list lead tile */
    UI_C_ART_INK,         /* placeholder note / glyph   */
    UI_C_COUNT
} UiColorId;

typedef enum {
    UI_THEME_DARK = 0,    /* warm cream on black (default) */
    UI_THEME_LIGHT = 1,   /* ink on warm paper             */
} UiThemeMode;

uint32_t   ui_theme_rgb(UiColorId id);
lv_color_t ui_theme_color(UiColorId id);
UiThemeMode ui_theme_mode(void);
void       ui_theme_set_mode(UiThemeMode mode);
/* "dark" / "light" from --theme or MUSICOS_THEME.  Returns 0 when the name is
 * unknown (the active palette stays unchanged). */
int        ui_theme_set_name(const char *name);

/* theme.conf ("theme=light").  load returns 0 when a value was applied, -1
 * when the file is missing or unreadable; save writes atomically. */
int        ui_theme_load(const char *path);
int        ui_theme_save(const char *path);

#define C_BG           ui_theme_color(UI_C_BG)
#define C_TEXT         ui_theme_color(UI_C_TEXT)
#define C_STRONG       ui_theme_color(UI_C_STRONG)
#define C_MUTED        ui_theme_color(UI_C_MUTED)
#define C_DIM          ui_theme_color(UI_C_DIM)
#define C_PASSED       ui_theme_color(UI_C_PASSED)
#define C_ACCENT       ui_theme_color(UI_C_ACCENT)
#define C_ACCENT_ROW   ui_theme_color(UI_C_ACCENT_ROW)
#define C_WARN         ui_theme_color(UI_C_WARN)
#define C_LINE         ui_theme_color(UI_C_LINE)
#define C_LINE_SOFT    ui_theme_color(UI_C_LINE_SOFT)
#define C_TRACK        ui_theme_color(UI_C_TRACK)
#define C_ELEV         ui_theme_color(UI_C_ELEV)
#define C_HOVER        ui_theme_color(UI_C_HOVER)
#define C_CHEVRON      ui_theme_color(UI_C_CHEVRON)
#define C_PRESS        ui_theme_color(UI_C_PRESS)
#define C_ACCENT_HI    ui_theme_color(UI_C_ACCENT_HI)
#define C_SCRIM        ui_theme_color(UI_C_SCRIM)
#define C_DIVIDER      ui_theme_color(UI_C_DIVIDER)
#define C_BATTERY_FILL ui_theme_color(UI_C_BATTERY_FILL)
#define C_BATTERY_LINE ui_theme_color(UI_C_BATTERY_LINE)
#define C_PANEL        ui_theme_color(UI_C_PANEL)
#define C_PANEL_DEEP   ui_theme_color(UI_C_PANEL_DEEP)
#define C_GRID         ui_theme_color(UI_C_GRID)
#define C_GRID_SOFT    ui_theme_color(UI_C_GRID_SOFT)
#define C_ACCENT_EDGE  ui_theme_color(UI_C_ACCENT_EDGE)
#define C_SCOPE_R      ui_theme_color(UI_C_SCOPE_R)
#define C_TAPE_SHELL   ui_theme_color(UI_C_TAPE_SHELL)
#define C_TAPE_PAPER   ui_theme_color(UI_C_TAPE_PAPER)
#define C_TAPE_INK     ui_theme_color(UI_C_TAPE_INK)
#define C_TAPE_RIBBON  ui_theme_color(UI_C_TAPE_RIBBON)
#define C_ART_BG       ui_theme_color(UI_C_ART_BG)
#define C_ART_INK      ui_theme_color(UI_C_ART_INK)

#define C_BG_RGB           ui_theme_rgb(UI_C_BG)
#define C_TEXT_RGB         ui_theme_rgb(UI_C_TEXT)
#define C_STRONG_RGB       ui_theme_rgb(UI_C_STRONG)
#define C_MUTED_RGB        ui_theme_rgb(UI_C_MUTED)
#define C_DIM_RGB          ui_theme_rgb(UI_C_DIM)
#define C_PASSED_RGB       ui_theme_rgb(UI_C_PASSED)
#define C_ACCENT_RGB       ui_theme_rgb(UI_C_ACCENT)
#define C_ACCENT_ROW_RGB   ui_theme_rgb(UI_C_ACCENT_ROW)
#define C_WARN_RGB         ui_theme_rgb(UI_C_WARN)
#define C_LINE_RGB         ui_theme_rgb(UI_C_LINE)
#define C_LINE_SOFT_RGB    ui_theme_rgb(UI_C_LINE_SOFT)
#define C_TRACK_RGB        ui_theme_rgb(UI_C_TRACK)
#define C_ELEV_RGB         ui_theme_rgb(UI_C_ELEV)
#define C_HOVER_RGB        ui_theme_rgb(UI_C_HOVER)
#define C_CHEVRON_RGB      ui_theme_rgb(UI_C_CHEVRON)
#define C_PRESS_RGB        ui_theme_rgb(UI_C_PRESS)
#define C_ACCENT_HI_RGB    ui_theme_rgb(UI_C_ACCENT_HI)
#define C_SCRIM_RGB        ui_theme_rgb(UI_C_SCRIM)
#define C_DIVIDER_RGB      ui_theme_rgb(UI_C_DIVIDER)
#define C_BATTERY_FILL_RGB ui_theme_rgb(UI_C_BATTERY_FILL)
#define C_BATTERY_LINE_RGB ui_theme_rgb(UI_C_BATTERY_LINE)
#define C_PANEL_RGB        ui_theme_rgb(UI_C_PANEL)
#define C_PANEL_DEEP_RGB   ui_theme_rgb(UI_C_PANEL_DEEP)
#define C_GRID_RGB         ui_theme_rgb(UI_C_GRID)
#define C_GRID_SOFT_RGB    ui_theme_rgb(UI_C_GRID_SOFT)
#define C_ACCENT_EDGE_RGB  ui_theme_rgb(UI_C_ACCENT_EDGE)
#define C_SCOPE_R_RGB      ui_theme_rgb(UI_C_SCOPE_R)
#define C_TAPE_SHELL_RGB   ui_theme_rgb(UI_C_TAPE_SHELL)
#define C_TAPE_PAPER_RGB   ui_theme_rgb(UI_C_TAPE_PAPER)
#define C_TAPE_INK_RGB     ui_theme_rgb(UI_C_TAPE_INK)
#define C_TAPE_RIBBON_RGB  ui_theme_rgb(UI_C_TAPE_RIBBON)
#define C_ART_BG_RGB       ui_theme_rgb(UI_C_ART_BG)
#define C_ART_INK_RGB      ui_theme_rgb(UI_C_ART_INK)

/* Clear the GL surface to the page background.  The GPU scenes call this
 * instead of an open-coded glClearColor(0, 0, 0, 1); the declaration lives
 * inside the function so this header stays usable from files that never link
 * GLES. */
static inline void ui_theme_clear_gl(void) {
    extern void glClearColor(float, float, float, float);
    uint32_t rgb = C_BG_RGB;
    glClearColor((float)((rgb >> 16) & 0xff) / 255.0f,
                 (float)((rgb >> 8) & 0xff) / 255.0f,
                 (float)(rgb & 0xff) / 255.0f, 1.0f);
}

/* Legacy spelling kept so ui.c call sites did not change in one step; ui.c is
 * the only file that used it.  Remove together with the REF-04 ui.c split. */
#define C_TEXT_STRONG C_STRONG

#endif /* PLAYER_UI_THEME_H */
