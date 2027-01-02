/* ui_fonts.c - see ui_fonts.h. */
#include "frontends/lvgl/ui/ui_fonts.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_scale.h"

/* Outline icons (ui/fonts/gen-icons.py), one face per size; the larger ones
 * serve the 2x UI.  A symbol without a drawing falls back to Montserrat. */
LV_FONT_DECLARE(ui_icons_14)
LV_FONT_DECLARE(ui_icons_16)
LV_FONT_DECLARE(ui_icons_20)
LV_FONT_DECLARE(ui_icons_24)
LV_FONT_DECLARE(ui_icons_28)
LV_FONT_DECLARE(ui_icons_32)
LV_FONT_DECLARE(ui_icons_40)
LV_FONT_DECLARE(ui_icons_60)
/* icons_2x.c: only the desktop build renders at 2x; the player must not link
 * font data no code path of it can reach. */
#if defined(MUSICOS_HOST) && !defined(MUSICOS_WASM)
LV_FONT_DECLARE(ui_icons_48)
LV_FONT_DECLARE(ui_icons_56)
LV_FONT_DECLARE(ui_icons_64)
LV_FONT_DECLARE(ui_icons_80)
LV_FONT_DECLARE(ui_icons_120)
#endif

#include <stdio.h>
#include <string.h>

/* Design sizes in px, in UiFontSize order.  The line height and base line are
 * the layout's values, not FreeType's (see tune_metrics). */
static const int FONT_PX[UI_FONT_SIZE_COUNT] = {20, 22, 26, 24, 30, 38};
static const int FONT_LINE[UI_FONT_SIZE_COUNT] = {25, 27, 31, 29, 37, 44};
static const int FONT_BASE[UI_FONT_SIZE_COUNT] = {5, 6, 6, 6, 8, 8};

/* FreeType reports very generous line boxes (42 px -> 61 px).  The layout was
 * designed against tighter line heights, so override the vertical metrics
 * instead of the glyph bitmaps.  base_line is measured from the bottom. */
static void tune_metrics(lv_font_t *f, int line_height, int base_line) {
    if (!f) return;
    f->line_height = line_height;
    f->base_line = base_line;
}

/* Split a ':'-separated chain into paths.  An empty or over-long segment is
 * dropped; the caller decides whether the remaining list is usable. */
static int split_chain(const char *chain, char paths[][UI_FONT_PATH_MAX],
                       int max) {
    int n = 0;
    if (!chain) return 0;
    while (*chain && n < max) {
        const char *sep = strchr(chain, ':');
        size_t len = sep ? (size_t)(sep - chain) : strlen(chain);
        if (len > 0 && len < UI_FONT_PATH_MAX) {
            memcpy(paths[n], chain, len);
            paths[n][len] = '\0';
            n++;
        }
        if (!sep) break;
        chain = sep + 1;
    }
    return n;
}

static void delete_faces(UiFonts *fonts) {
    for (int s = 0; s < fonts->chain_len; s++) {
        for (int i = 0; i < UI_FONT_SIZE_COUNT; i++) {
            if (fonts->chain[s][i]) lv_freetype_font_delete(fonts->chain[s][i]);
            fonts->chain[s][i] = NULL;
        }
    }
    fonts->chain_len = 0;
    if (fonts->letter_face) lv_freetype_font_delete(fonts->letter_face);
    fonts->letter = fonts->letter_face = NULL;
    for (int i = 0; i < 2; i++) {
        if (fonts->number[i]) lv_freetype_font_delete(fonts->number[i]);
        fonts->number[i] = NULL;
    }
    fonts->text_xs = fonts->text_sm = fonts->text_md = fonts->text_base =
        fonts->text_lg = fonts->text_xl = NULL;
}

/* FreeType callback saved on first face creation so curly quotes in CJK-only
 * fonts (e.g. Source Han Sans / Noto Sans CJK, where U+2018/2019/201C/201D
 * carry fullwidth em-boxes without OpenType `palt`) can be trimmed to
 * proportional widths without touching Latin-first fonts. */
static bool (*g_ft_get_glyph_dsc)(const lv_font_t *font,
                                  lv_font_glyph_dsc_t *dsc_out,
                                  uint32_t letter, uint32_t letter_next);

static bool ft_get_glyph_dsc_palt(const lv_font_t *font,
                                  lv_font_glyph_dsc_t *dsc_out,
                                  uint32_t letter, uint32_t letter_next) {
    if (!g_ft_get_glyph_dsc ||
        !g_ft_get_glyph_dsc(font, dsc_out, letter, letter_next))
        return false;
    if ((letter == 0x2018u || letter == 0x2019u ||
         letter == 0x201Cu || letter == 0x201Du) &&
        dsc_out->box_w > 0 &&
        (uint32_t)dsc_out->adv_w * 3u >= (uint32_t)font->line_height * 2u &&
        (uint32_t)dsc_out->box_w * 2u <= (uint32_t)dsc_out->adv_w) {
        int pad = font->line_height >= 36 ? 2 : 1;
        dsc_out->ofs_x = (int16_t)pad;
        dsc_out->adv_w = (uint16_t)(dsc_out->box_w + 2 * pad);
    }
    return true;
}

static lv_font_t *make_face(const char *path, int px) {
    lv_font_t *f = lv_freetype_font_create(path,
                                           LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                           px, LV_FREETYPE_FONT_STYLE_NORMAL);
    if (f && f->get_glyph_dsc && f->get_glyph_dsc != ft_get_glyph_dsc_palt) {
        g_ft_get_glyph_dsc = f->get_glyph_dsc;
        f->get_glyph_dsc = ft_get_glyph_dsc_palt;
    }
    return f;
}

static UiFonts *g_live;
static char g_fallback_paths[UI_FONT_CHAIN_MAX][UI_FONT_PATH_MAX];
static int g_fallback_count;

const lv_font_t *ui_icon(int design_px) {
    if (!g_live) return &lv_font_montserrat_24;
    if (design_px <= 14) return g_live->icon_xs;
    if (design_px <= 16) return g_live->icon_sm;
    if (design_px <= 20) return g_live->icon_md;
    if (design_px <= 24) return g_live->icon_lg;
    if (design_px <= 28) return g_live->icon_xl;
    if (design_px <= 32) return g_live->icon_2xl;
    if (design_px <= 40) return g_live->icon_3xl;
    return g_live->icon_hero;
}

const lv_font_t *ui_font_number(int xl) {
    if (!g_live) return &lv_font_montserrat_48;
    lv_font_t **f = &g_live->number[xl ? 1 : 0];
    if (!*f && g_live->primary[0]) {
        int px = (xl ? 176 : 112) * ui_scale();
        *f = make_face(g_live->primary, px);
        /* Digits have no descenders: the box is the cap height plus air. */
        tune_metrics(*f, px * 7 / 8, px / 14);
    }
    return *f ? *f : g_live->letter;
}

int ui_fonts_init(UiFonts *fonts, const char *font_chain) {
    if (!fonts) return -1;
    *fonts = (UiFonts){0};
    g_live = fonts;
    g_fallback_count = 0;

    char paths[UI_FONT_CHAIN_MAX][UI_FONT_PATH_MAX];
    int npaths = split_chain(font_chain, paths, UI_FONT_CHAIN_MAX);
    const int k = ui_scale();       /* render glyphs at 2x on DPR2 */

    /* One face per size per chain slot.  A slot that fails at any size is
     * dropped whole: a partial slot would leave some sizes falling back to
     * Montserrat in the middle of the chain. */
    for (int s = 0; s < npaths; s++) {
        lv_font_t *faces[UI_FONT_SIZE_COUNT] = {0};
        int ok = 1;
        for (int i = 0; i < UI_FONT_SIZE_COUNT; i++) {
            faces[i] = make_face(paths[s], FONT_PX[i] * k);
            if (!faces[i]) ok = 0;
        }
        if (!ok) {
            for (int i = 0; i < UI_FONT_SIZE_COUNT; i++)
                if (faces[i]) lv_freetype_font_delete(faces[i]);
            LOG_I("ui", "font create failed for %s, slot skipped\n", paths[s]);
            continue;
        }
        if (fonts->chain_len == 0) {
            fonts->letter = fonts->letter_face = make_face(paths[s], 84 * k);
            tune_metrics(fonts->letter_face, 84 * k, 13 * k);
            snprintf(fonts->primary, sizeof(fonts->primary), "%s", paths[s]);
        }
        for (int i = 0; i < UI_FONT_SIZE_COUNT; i++) {
            fonts->chain[fonts->chain_len][i] = faces[i];
            tune_metrics(faces[i], FONT_LINE[i] * k, FONT_BASE[i] * k);
        }
        fonts->chain_len++;
    }

    if (fonts->chain_len > 0) {
        fonts->freetype = 1;
        /* Chain the sizes: slot 0 falls back to slot 1, then slot 2, ...  The
         * last slot keeps fallback = NULL. */
        for (int s = 0; s + 1 < fonts->chain_len; s++)
            for (int i = 0; i < UI_FONT_SIZE_COUNT; i++)
                fonts->chain[s][i]->fallback = fonts->chain[s + 1][i];

        fonts->text_xs = fonts->chain[0][UI_FONT_XS];
        fonts->text_sm = fonts->chain[0][UI_FONT_SM];
        fonts->text_md = fonts->chain[0][UI_FONT_MD];
        fonts->text_base = fonts->chain[0][UI_FONT_BASE];
        fonts->text_lg = fonts->chain[0][UI_FONT_LG];
        fonts->text_xl = fonts->chain[0][UI_FONT_XL];

        LOG_I("ui", "font chain: %s (%d font files)\n", font_chain,
              fonts->chain_len);
        LOG_I("ui", "font metrics: xs=%d/%d sm=%d/%d base=%d/%d md=%d/%d lg=%d/%d xl=%d/%d\n",
                lv_font_get_line_height(fonts->text_xs), fonts->text_xs->base_line,
                lv_font_get_line_height(fonts->text_sm), fonts->text_sm->base_line,
                lv_font_get_line_height(fonts->text_base), fonts->text_base->base_line,
                lv_font_get_line_height(fonts->text_md), fonts->text_md->base_line,
                lv_font_get_line_height(fonts->text_lg), fonts->text_lg->base_line,
                lv_font_get_line_height(fonts->text_xl), fonts->text_xl->base_line);
    } else if (font_chain && font_chain[0]) {
        LOG_I("ui", "FreeType font create failed for %s\n", font_chain);
    }

    if (!fonts->letter) fonts->letter = &lv_font_montserrat_48;
    if (!fonts->text_xs) fonts->text_xs = (lv_font_t *)&lv_font_montserrat_14;
    if (!fonts->text_sm) fonts->text_sm = (lv_font_t *)&lv_font_montserrat_16;
    if (!fonts->text_md) fonts->text_md = (lv_font_t *)&lv_font_montserrat_20;
    if (!fonts->text_base) fonts->text_base = (lv_font_t *)&lv_font_montserrat_20;
    if (!fonts->text_lg) fonts->text_lg = (lv_font_t *)&lv_font_montserrat_24;
    if (!fonts->text_xl) fonts->text_xl = (lv_font_t *)&lv_font_montserrat_32;

    /* The icon faces are bitmaps and do not scale: the 2x UI binds the ones
     * drawn at twice the size. */
#if defined(MUSICOS_HOST) && !defined(MUSICOS_WASM)
    if (ui_scale() >= 2) {
        fonts->icon_xs = &ui_icons_28;
        fonts->icon_sm = &ui_icons_32;
        fonts->icon_md = &ui_icons_40;
        fonts->icon_lg = &ui_icons_48;
        fonts->icon_xl = &ui_icons_56;
        fonts->icon_2xl = &ui_icons_64;
        fonts->icon_3xl = &ui_icons_80;
        fonts->icon_hero = &ui_icons_120;
        return 0;
    }
#endif
    fonts->icon_xs = &ui_icons_14;
    fonts->icon_sm = &ui_icons_16;
    fonts->icon_md = &ui_icons_20;
    fonts->icon_lg = &ui_icons_24;
    fonts->icon_xl = &ui_icons_28;
    fonts->icon_2xl = &ui_icons_32;
    fonts->icon_3xl = &ui_icons_40;
    fonts->icon_hero = &ui_icons_60;
    return 0;
}

int ui_fonts_append_fallback(const char *path) {
    if (!g_live || !path || !path[0]) return -1;
    if (!g_live->freetype || g_live->chain_len <= 0) return -1;
    for (int i = 0; i < g_fallback_count; i++) {
        if (!strcmp(g_fallback_paths[i], path)) return 0;
    }
    if (g_live->chain_len >= UI_FONT_CHAIN_MAX) return -1;

    const int k = ui_scale();
    lv_font_t *faces[UI_FONT_SIZE_COUNT] = {0};
    for (int i = 0; i < UI_FONT_SIZE_COUNT; i++) {
        faces[i] = make_face(path, FONT_PX[i] * k);
        if (!faces[i]) {
            for (int j = 0; j < i; j++) lv_freetype_font_delete(faces[j]);
            LOG_I("ui", "fallback font create failed for %s\n", path);
            return -1;
        }
    }

    int slot = g_live->chain_len;
    for (int i = 0; i < UI_FONT_SIZE_COUNT; i++) {
        tune_metrics(faces[i], FONT_LINE[i] * k, FONT_BASE[i] * k);
        g_live->chain[slot][i] = faces[i];
        g_live->chain[slot - 1][i]->fallback = faces[i];
    }
    g_live->chain_len = slot + 1;
    if (g_fallback_count < UI_FONT_CHAIN_MAX) {
        snprintf(g_fallback_paths[g_fallback_count], UI_FONT_PATH_MAX, "%s", path);
        g_fallback_count++;
    }

    lv_obj_t *scr = lv_screen_active();
    if (scr) {
        lv_obj_refresh_style(scr, LV_PART_ANY, LV_STYLE_TEXT_FONT);
        lv_obj_invalidate(scr);
    }
    LOG_I("ui", "attached fallback font: %s (chain_len=%d)\n", path,
          g_live->chain_len);
    return 0;
}

void ui_fonts_destroy(UiFonts *fonts) {
    if (!fonts || !fonts->freetype) return;
    delete_faces(fonts);
    fonts->freetype = 0;
    if (g_live == fonts) {
        g_live = NULL;
        g_fallback_count = 0;
    }
}
