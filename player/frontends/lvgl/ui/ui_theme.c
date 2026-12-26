/* ui_theme.c - the dark and light palettes behind ui_theme.h.
 *
 * The player grew up on a warm-cream-on-black palette (the Walkman OLED look),
 * and page files copied those hex values.  They now ask for a role
 * (UI_C_ACCENT, UI_C_SCRIM, ...) and this file answers from the active table.
 *
 * The two tables share every role, so a light build does not need a second
 * set of page code:
 *
 *   - text roles are re-derived from near-black instead of near-white, and
 *     the muted/dim steps keep the same relative order;
 *   - C_ACCENT becomes a dark ink (0x8a5a24).  It is used both as text
 *     ("playing" titles) and as a filled button with C_BG text, so on paper it
 *     has to be dark enough for the first and light enough for white text on
 *     top; the dark palette's 0xd9ac78 was only legible in the second case;
 *   - surfaces (C_ELEV/C_PANEL) go to pure white on a paper page, with
 *     C_LINE/C_LINE_SOFT carrying the separation;
 *   - C_SCRIM stays a dark veil: a white scrim would erase the page behind a
 *     modal instead of dimming it.  The 30-70% opacity stays at the call site;
 *   - the cassette material colours are physical (shell, paper, ribbon), not
 *     UI states, so both tables keep them.  The visualizer canvas itself is
 *     drawn with its own dark art constants and is intentionally not themed
 *     yet;
 *   - the album-art slot has its own pair: near-black tile + grey note on the
 *     dark table, soft grey tile + dark grey note on the light one.  It is
 *     media content, not a card, so it should neither become a white hole on
 *     paper nor a black band across a bright page.
 */

#include "frontends/lvgl/ui/ui_theme.h"
#include "shared/fsutil.h"

#include <stddef.h>
#include <string.h>

static const uint32_t k_dark[UI_C_COUNT] = {
    [UI_C_BG] =            0x000000,
    [UI_C_TEXT] =          0xe4e0d7,
    [UI_C_STRONG] =        0xf2eee5,
    [UI_C_MUTED] =         0xc7c3ba,
    [UI_C_DIM] =           0xaca79f,
    [UI_C_PASSED] =        0x8b867f,
    [UI_C_ACCENT] =        0xd9ac78,
    [UI_C_ACCENT_ROW] =    0xc8a46a,
    [UI_C_WARN] =          0xd88f7c,
    [UI_C_LINE] =          0x2e2f32,
    [UI_C_LINE_SOFT] =     0x28292c,
    [UI_C_TRACK] =         0x3a3b3e,
    [UI_C_ELEV] =          0x202123,
    [UI_C_HOVER] =         0x242527,
    [UI_C_CHEVRON] =       0x74757a,
    [UI_C_PRESS] =         0xe6a18f,
    [UI_C_ACCENT_HI] =     0xe6c59b,
    [UI_C_SCRIM] =         0x000000,
    [UI_C_DIVIDER] =       0x4b4c50,
    [UI_C_BATTERY_FILL] =  0xb6b2aa,
    [UI_C_BATTERY_LINE] =  0x73716c,
    [UI_C_PANEL] =         0x0b0b0d,
    [UI_C_PANEL_DEEP] =    0x08080a,
    [UI_C_GRID] =          0x1c1d20,
    [UI_C_GRID_SOFT] =     0x17181a,
    [UI_C_ACCENT_EDGE] =   0x5a4a33,
    [UI_C_SCOPE_R] =       0x88bac4,
    [UI_C_TAPE_SHELL] =    0x1b1d20,
    [UI_C_TAPE_PAPER] =    0xd8d0bd,
    [UI_C_TAPE_INK] =      0x3c362e,
    [UI_C_TAPE_RIBBON] =   0x6b4f37,
    [UI_C_ART_BG] =        0x202123,
    [UI_C_ART_INK] =       0xaca79f,
};

static const uint32_t k_light[UI_C_COUNT] = {
    [UI_C_BG] =            0xf7f4ee,
    [UI_C_TEXT] =          0x1c1a17,
    [UI_C_STRONG] =        0x0e0d0b,
    [UI_C_MUTED] =         0x55524b,
    [UI_C_DIM] =           0x7c7870,
    [UI_C_PASSED] =        0xa6a199,
    [UI_C_ACCENT] =        0x8a5a24,
    [UI_C_ACCENT_ROW] =    0xa06a2c,
    [UI_C_WARN] =          0xa44a34,
    [UI_C_LINE] =          0xddd8cd,
    [UI_C_LINE_SOFT] =     0xe6e1d7,
    [UI_C_TRACK] =         0xd6d1c6,
    [UI_C_ELEV] =          0xffffff,
    [UI_C_HOVER] =         0xebe7de,
    [UI_C_CHEVRON] =       0x6f6b63,
    [UI_C_PRESS] =         0x7a3f2c,
    [UI_C_ACCENT_HI] =     0xa06b30,
    [UI_C_SCRIM] =         0x1c1a16,
    [UI_C_DIVIDER] =       0xb9b4a9,
    [UI_C_BATTERY_FILL] =  0x4a463f,
    [UI_C_BATTERY_LINE] =  0x8a857b,
    [UI_C_PANEL] =         0xffffff,
    [UI_C_PANEL_DEEP] =    0xf1ede4,
    [UI_C_GRID] =          0xd8d3c8,
    [UI_C_GRID_SOFT] =     0xe4dfd4,
    [UI_C_ACCENT_EDGE] =   0xc9a06a,
    [UI_C_SCOPE_R] =       0x2f7d8a,
    [UI_C_TAPE_SHELL] =    0x1b1d20,
    [UI_C_TAPE_PAPER] =    0xd8d0bd,
    [UI_C_TAPE_INK] =      0x3c362e,
    [UI_C_TAPE_RIBBON] =   0x6b4f37,
    [UI_C_ART_BG] =        0xe8e3d9,
    [UI_C_ART_INK] =       0x5f5b53,
};

static const uint32_t *g_palette = k_dark;
static UiThemeMode g_mode = UI_THEME_DARK;

uint32_t ui_theme_rgb(UiColorId id) {
    if ((unsigned)id >= (unsigned)UI_C_COUNT) return 0;
    return g_palette[id];
}

lv_color_t ui_theme_color(UiColorId id) {
    return lv_color_hex(ui_theme_rgb(id));
}

UiThemeMode ui_theme_mode(void) { return g_mode; }

void ui_theme_set_mode(UiThemeMode mode) {
    g_mode = mode == UI_THEME_LIGHT ? UI_THEME_LIGHT : UI_THEME_DARK;
    g_palette = g_mode == UI_THEME_LIGHT ? k_light : k_dark;
}

int ui_theme_set_name(const char *name) {
    if (!name || !*name) return -1;
    if (strcmp(name, "dark") == 0) {
        ui_theme_set_mode(UI_THEME_DARK);
        return 0;
    }
    if (strcmp(name, "light") == 0) {
        ui_theme_set_mode(UI_THEME_LIGHT);
        return 0;
    }
    return -1;
}

int ui_theme_load(const char *path) {
    char buf[256];
    if (!path || fsutil_read_text(path, buf, sizeof(buf)) < 0) return -1;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) {
            *nl = 0;
            nl++;
        }
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) == 0 &&
            strcmp(key, "theme") == 0)
            return ui_theme_set_name(value) == 0 ? 0 : -1;
        line = nl;
    }
    return -1;
}

int ui_theme_save(const char *path) {
    if (!path) return -1;
    return fsutil_write_atomic_fmt(
        path, "theme=%s\n",
        ui_theme_mode() == UI_THEME_LIGHT ? "light" : "dark");
}
