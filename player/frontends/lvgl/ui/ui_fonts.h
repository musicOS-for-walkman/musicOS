/* ui_fonts.h - the one font set the player hands to every page.
 *
 * Before this existed, ui.c created six FreeType text faces and seven
 * Montserrat icon faces, and each page received a private `*Style` struct that
 * was nothing but a subset of them:
 *
 *   SettingsStyle (9 fields)  UsbDacStyle (11)
 *   BrowserStyle  (6)         PowerUIStyle (6)
 *
 * ui.c filled all four field by field at four call sites.  The structs had no
 * other members, so they were pure duplication of this type.
 *
 * The text names are semantic on purpose.  The old names lied: `font15` was
 * 17 px, `font19` was 21 px (larger than `font20`) and `font38` was 42 px, so
 * "make the small text one point smaller" was a trap.  Sizes are kept in the
 * comments and in ui_fonts.c only.
 */
#ifndef PLAYER_UI_FONTS_H
#define PLAYER_UI_FONTS_H

#include "lvgl/lvgl.h"

/* Text faces are built from a chain of font files separated by ':' (ADR-0089).
 * The stock Walkman fonts are split across three files (Latin in SST UI,
 * Chinese in DFHei, CJK punctuation/kana in SSTJpPro), so one path is no
 * longer enough.  Each size gets one face per chain slot, linked through
 * lv_font_t::fallback: a glyph missing from slot 0 is looked up in slot 1,
 * then slot 2, and so on. */
#define UI_FONT_CHAIN_MAX 6
#define UI_FONT_PATH_MAX  192

/* Size order is also the creation order; the pixel values live in ui_fonts.c. */
typedef enum {
    UI_FONT_XS = 0,   /* 20 px */
    UI_FONT_SM,       /* 22 px */
    UI_FONT_MD,       /* 26 px */
    UI_FONT_BASE,     /* 24 px */
    UI_FONT_LG,       /* 30 px */
    UI_FONT_XL,       /* 38 px */
    UI_FONT_SIZE_COUNT
} UiFontSize;

typedef struct {
    lv_font_t *text_xs;    /* 20 px, FreeType; caption / tile sub-lines */
    lv_font_t *text_sm;    /* 22 px; status bar, secondary rows        */
    lv_font_t *text_md;    /* 26 px; row values, Bluetooth details     */
    lv_font_t *text_base;  /* 24 px; row titles, body text            */
    lv_font_t *text_lg;    /* 30 px; screen titles                    */
    lv_font_t *text_xl;    /* 38 px; big numerals                     */

    /* 84 px; the letter shown while a library list scrolls.  Slot 0 only: it
     * draws A-Z and #. */
    const lv_font_t *letter;
    lv_font_t *letter_face;     /* the FreeType object behind it, or NULL */

    /* Use ui_font_number(): made on first use. */
    lv_font_t *number[2];
    char primary[UI_FONT_PATH_MAX];

    const lv_font_t *icon_xs;   /* 14 px */
    const lv_font_t *icon_sm;   /* 16 px */
    const lv_font_t *icon_md;   /* 20 px */
    const lv_font_t *icon_lg;   /* 24 px */
    const lv_font_t *icon_xl;   /* 28 px */
    const lv_font_t *icon_2xl;  /* 32 px */
    const lv_font_t *icon_3xl;  /* 40 px */
    const lv_font_t *icon_hero; /* 60 px, play and pause only */

    /* 1 when the text faces are FreeType objects that must be deleted. */
    int freetype;

    /* Every FreeType face the chain produced, [slot][size].  Slot 0 is the
     * primary (the text_* pointers above alias it); `chain_len` is how many
     * slots were actually created.  Kept so destroy() can free them and so
     * the log can show what resolved. */
    lv_font_t *chain[UI_FONT_CHAIN_MAX][UI_FONT_SIZE_COUNT];
    int chain_len;
} UiFonts;

/* Icons LVGL has no LV_SYMBOL_* for (see ui/fonts/gen-icons.py). */
#define UI_ICON_CASSETTE   "\xEE\x80\x80"
#define UI_ICON_BRIGHTNESS "\xEE\x80\x81"
#define UI_ICON_CLOCK      "\xEE\x80\x82"
#define UI_ICON_INFO       "\xEE\x80\x83"
#define UI_ICON_EQUALIZER  "\xEE\x80\x84"
#define UI_ICON_ALBUM      "\xEE\x80\x85"
#define UI_ICON_ARTIST     "\xEE\x80\x86"
#define UI_ICON_STAR       "\xEE\x80\x87"
#define UI_ICON_GRID       "\xEE\x80\x88"
#define UI_ICON_HEADPHONES "\xEE\x80\x89"
#define UI_ICON_SHIFT      "\xEE\x80\x8A"

/* Icon face for a design-size in px (14/16/20/24/28/32/40): the 2x UI needs
 * bigger symbol glyphs, so pages must ask here instead of hardcoding a
 * ui_icons_XX face. */
const lv_font_t *ui_icon(int design_px);

/* 112 px (xl = 0) or 176 px digits, for the percentage in the sync ring and
 * the volume.  Slot 0 only, so draw nothing but digits and plain signs with
 * it.  The face is made on first use: most sessions never need it. */
const lv_font_t *ui_font_number(int xl);

/* Loads the text faces from `font_chain` (may be NULL) and binds the icon
 * faces.  `font_chain` is a ':'-separated list of up to UI_FONT_CHAIN_MAX
 * readable font files; the first one is the primary and the rest are its
 * fallbacks in order.  A file that cannot be opened is skipped, and when
 * nothing loads the built-in Montserrat fonts are used, so the result is
 * always usable.  Returns 0 on success. */
int ui_fonts_init(UiFonts *fonts, const char *font_chain);

/* Appends an extra FreeType font file to the active font chain's fallback list
 * without changing any existing lv_font_t pointer held by LVGL widgets, then
 * refreshes active screen styles so previously missing glyphs render at once.
 * Returns 0 on success (including if already attached), -1 on failure. */
int ui_fonts_append_fallback(const char *path);

/* Deletes the FreeType faces; safe on a zeroed struct and safe to call twice. */
void ui_fonts_destroy(UiFonts *fonts);

#endif /* PLAYER_UI_FONTS_H */
