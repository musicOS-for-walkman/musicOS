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
 *
 * The user can pick another accent (k_accents).  Each preset names one colour
 * per table, chosen for at least 4.5:1 against that table's C_BG because the
 * accent is used as text and as a button fill under C_BG text; the edge, row
 * and pressed shades are mixed from it.  No preset is red: C_WARN has to stay
 * recognisable as the error colour.  A custom accent is one colour for both
 * tables and gets the same 4.5:1 from ui_theme_readable().
 *
 * C_ON_ACCENT follows the accent: black or white, whichever reads better.  The
 * choice is made when the accent or the table changes, not per draw.
 */

#include "frontends/lvgl/ui/ui_theme.h"
#include "shared/fsutil.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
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
    [UI_C_ON_ACCENT] =     0x000000,
    [UI_C_DISABLED] =      0x55565a,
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
    [UI_C_ON_ACCENT] =     0xffffff,
    [UI_C_DISABLED] =      0xafaaa0,
};

typedef struct {
    const char *name;      /* theme.conf value */
    uint32_t dark, light;
} AccentPreset;

static const AccentPreset k_accents[UI_ACCENT_COUNT] = {
    [UI_ACCENT_AMBER] =  { "amber",  0xd9ac78, 0x8a5a24 },
    [UI_ACCENT_ORANGE] = { "orange", 0xf0924a, 0x9a4a10 },
    [UI_ACCENT_YELLOW] = { "yellow", 0xe8d06a, 0x75600f },
    [UI_ACCENT_GREEN] =  { "green",  0x96c983, 0x3f7030 },
    [UI_ACCENT_TEAL] =   { "teal",   0x6fc7bd, 0x1f7069 },
    [UI_ACCENT_BLUE] =   { "blue",   0x86b4f0, 0x2a62a8 },
    [UI_ACCENT_VIOLET] = { "violet", 0xb7a1ec, 0x6a4bb0 },
    [UI_ACCENT_ROSE] =   { "rose",   0xe89abb, 0x9c3f66 },
    [UI_ACCENT_CUSTOM] = { "custom", 0, 0 },   /* g_custom_shown */
};

static const uint32_t *g_palette = k_dark;
static UiThemeMode g_mode = UI_THEME_DARK;
static UiAccent g_accent = UI_ACCENT_AMBER;
static uint32_t g_custom = 0xd9ac78;
/* g_custom made readable on each table; ui_theme_rgb() runs per draw. */
static uint32_t g_custom_shown[2] = { 0xd9ac78, 0x8a5a24 };

/* `pct` percent of `to` over `from`, per channel. */
static uint32_t mix_rgb(uint32_t from, uint32_t to, int pct) {
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int a = (int)((from >> shift) & 0xff), b = (int)((to >> shift) & 0xff);
        out |= (uint32_t)(a + (b - a) * pct / 100) << shift;
    }
    return out;
}

static float luminance(uint32_t rgb) {
    float v[3];
    for (int i = 0; i < 3; i++) {
        float x = (float)((rgb >> (16 - 8 * i)) & 0xff) / 255.0f;
        v[i] = x <= 0.03928f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f);
    }
    return 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
}

static uint32_t readable_on(uint32_t rgb, int light) {
    float bg = luminance((light ? k_light : k_dark)[UI_C_BG]) + 0.05f;
    /* Darkening keeps the hue as it is.  Lightening first raises the
     * brightness and only then adds white, which would wash the colour out. */
    uint32_t r = rgb >> 16 & 0xff, g = rgb >> 8 & 0xff, b = rgb & 0xff;
    uint32_t top = r > g ? r : g;
    if (b > top) top = b;
    uint32_t bright = top ? (r * 255 / top) << 16 | (g * 255 / top) << 8 |
                                b * 255 / top
                          : 0xffffff;
    uint32_t out = rgb;
    for (int pct = light ? 100 : 0; pct <= 200; pct += 2) {
        if (pct <= 100) out = light ? rgb : mix_rgb(rgb, bright, pct);
        else out = light ? mix_rgb(rgb, 0x000000, pct - 100)
                         : mix_rgb(bright, 0xffffff, pct - 100);
        float c = luminance(out) + 0.05f;
        if ((light ? bg / c : c / bg) >= 4.5f) break;
    }
    return out;
}

/* Two traces drawn in nearly the same colour cannot be told apart. */
static int looks_like(uint32_t a, uint32_t b) {
    int d = 0;
    for (int shift = 0; shift <= 16; shift += 8)
        d += abs((int)((a >> shift) & 0xff) - (int)((b >> shift) & 0xff));
    return d < 75;
}

static uint32_t g_on_accent;      /* valid for any accent but amber */

static void pick_on_accent(void) {
    float c = luminance(ui_theme_accent_rgb(g_accent)) + 0.05f;
    g_on_accent = 1.05f / c > c / 0.05f ? 0xffffff : 0x000000;
}

uint32_t ui_theme_readable(uint32_t rgb) {
    return readable_on(rgb & 0xffffff, g_mode == UI_THEME_LIGHT);
}

uint32_t ui_theme_custom(void) { return g_custom; }

void ui_theme_set_custom(uint32_t rgb) {
    g_custom = rgb & 0xffffff;
    g_custom_shown[0] = readable_on(g_custom, 0);
    g_custom_shown[1] = readable_on(g_custom, 1);
    pick_on_accent();
}

uint32_t ui_theme_accent_rgb(UiAccent accent) {
    if (accent == UI_ACCENT_CUSTOM)
        return g_custom_shown[g_mode == UI_THEME_LIGHT];
    if ((unsigned)accent >= (unsigned)UI_ACCENT_COUNT) accent = UI_ACCENT_AMBER;
    return g_mode == UI_THEME_LIGHT ? k_accents[accent].light
                                    : k_accents[accent].dark;
}

uint32_t ui_theme_rgb(UiColorId id) {
    if ((unsigned)id >= (unsigned)UI_C_COUNT) return 0;
    if (g_accent == UI_ACCENT_AMBER) return g_palette[id];
    int light = g_mode == UI_THEME_LIGHT;
    uint32_t c = ui_theme_accent_rgb(g_accent);
    switch (id) {
    case UI_C_ACCENT:      return c;
    case UI_C_ACCENT_ROW:  return light ? mix_rgb(c, 0xffffff, 12)
                                        : mix_rgb(c, 0x000000, 8);
    case UI_C_ACCENT_HI:   return mix_rgb(c, 0xffffff, light ? 14 : 35);
    case UI_C_ACCENT_EDGE: return light ? mix_rgb(c, 0xffffff, 45)
                                        : mix_rgb(c, 0x000000, 60);
    case UI_C_ON_ACCENT:   return g_on_accent;
    case UI_C_SCOPE_R:
        return looks_like(c, g_palette[id]) ? g_palette[UI_C_ACCENT]
                                            : g_palette[id];
    default:               return g_palette[id];
    }
}

UiAccent ui_theme_accent(void) { return g_accent; }

void ui_theme_set_accent(UiAccent accent) {
    g_accent = (unsigned)accent < (unsigned)UI_ACCENT_COUNT ? accent
                                                           : UI_ACCENT_AMBER;
    pick_on_accent();
}

static int set_accent_name(const char *name) {
    for (int i = 0; name && i < UI_ACCENT_COUNT; i++) {
        if (strcmp(name, k_accents[i].name) == 0) {
            ui_theme_set_accent((UiAccent)i);
            return 0;
        }
    }
    return -1;
}

lv_color_t ui_theme_color(UiColorId id) {
    return lv_color_hex(ui_theme_rgb(id));
}

UiThemeMode ui_theme_mode(void) { return g_mode; }

void ui_theme_set_mode(UiThemeMode mode) {
    g_mode = mode == UI_THEME_LIGHT ? UI_THEME_LIGHT : UI_THEME_DARK;
    g_palette = g_mode == UI_THEME_LIGHT ? k_light : k_dark;
    pick_on_accent();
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

static int set_custom_hex(const char *hex) {
    if (strlen(hex) != 6 || strspn(hex, "0123456789abcdefABCDEF") != 6)
        return -1;
    ui_theme_set_custom((uint32_t)strtoul(hex, NULL, 16));
    return 0;
}

int ui_theme_load(const char *path) {
    char buf[256];
    if (!path || fsutil_read_text(path, buf, sizeof(buf)) < 0) return -1;
    int applied = 0;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) {
            *nl = 0;
            nl++;
        }
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) == 0) {
            if (strcmp(key, "theme") == 0)
                applied |= ui_theme_set_name(value) == 0;
            else if (strcmp(key, "accent") == 0)
                applied |= set_accent_name(value) == 0;
            else if (strcmp(key, "custom") == 0)
                applied |= set_custom_hex(value) == 0;
        }
        line = nl;
    }
    return applied ? 0 : -1;
}

int ui_theme_save(const char *path) {
    if (!path) return -1;
    return fsutil_write_atomic_fmt(
        path, "theme=%s\naccent=%s\ncustom=%06x\n",
        ui_theme_mode() == UI_THEME_LIGHT ? "light" : "dark",
        k_accents[g_accent].name, (unsigned)g_custom);
}
