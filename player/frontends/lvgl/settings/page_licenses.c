// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../../LICENSE-EXCEPTION.md. */
/* settings/page_licenses.c - Open Source Licenses & third-party notices page.
 *
 * Reached from Settings -> About -> Open Source Licenses. Uses a dedicated
 * LV_FLEX_FLOW_COLUMN wrapper under s->host so wrapped bilingual license cards
 * size themselves automatically without altering s->host's layout flags.
 */
#include "frontends/lvgl/settings/internal.h"

#include <unistd.h>

typedef struct {
    const char *name;
    const char *license;
} ThirdPartyLicense;

static const ThirdPartyLicense k_third_party[] = {
    { "Linux / Buildroot / BusyBox / BlueZ",
      "GPL-2.0 / GPL-2.0-or-later" },
    { "alsa-utils / e2fsprogs / util-linux",
      "GPL-2.0 / GPL-2.0-or-later" },
    { "dosfstools",
      "GPL-3.0-or-later" },
    { "GNU glibc / ALSA lib / GLib / libsbc",
      "LGPL-2.1-or-later" },
    { "FFmpeg (LGPL audio-only build)",
      "LGPL-2.1-or-later" },
    { "TagLib / mpg123 / libunistring",
      "LGPL-2.1 / MPL-1.1" },
    { "LVGL / BlueALSA / Dropbear / Avahi",
      "MIT / LGPL-2.1-or-later" },
    { "OpenSSL 3 / libldac / android-tools",
      "Apache-2.0" },
    { "FreeType / libjpeg-turbo / FLAC / SQLite / zlib",
      "FTL / BSD / IJG / Xiph / Zlib / Public Domain" },
    { "Web Daemon (Rust) & Web UI (React)",
      "MIT / Apache-2.0 (Tokio, Axum, Serde, React, Lucide)" },
};

static lv_obj_t *lic_section(lv_obj_t *col, const lv_font_t *font,
                             const char *text) {
    lv_obj_t *l = lv_label_create(col);
    lv_label_set_text(l, text);
    lv_obj_set_width(l, 432);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, C_DIM, 0);
    lv_obj_set_style_pad_top(l, 8, 0);
    return l;
}

static lv_obj_t *lic_card(lv_obj_t *col) {
    lv_obj_t *card = ui_card(col, 0, 0, 432, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(card, 16, 0);
    lv_obj_set_style_pad_hor(card, 18, 0);
    lv_obj_set_layout(card, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 8, 0);
    return card;
}

static void lic_card_text(lv_obj_t *card, const char *text,
                          const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, text);
    lv_obj_set_width(l, 396);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_line_space(l, 4, 0);
}

void build_licenses(SettingsUI *s) {
    if (!s || !s->host || !s->fonts) return;

    lv_obj_t *col = lv_obj_create(s->host);
    lv_obj_remove_style_all(col);
    lv_obj_set_pos(col, 0, 0);
    lv_obj_set_size(col, UI_SCREEN_W, LV_SIZE_CONTENT);
    lv_obj_set_layout(col, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_top(col, 12, 0);
    lv_obj_set_style_pad_bottom(col, 32, 0);
    lv_obj_set_style_pad_hor(col, 24, 0);
    lv_obj_set_style_pad_row(col, 12, 0);

    /* 1. musicOS core licensing */
    lic_section(col, s->fonts->text_sm, TR(STR_SET_LIC_SEC_MUSICOS));
    lv_obj_t *core = lic_card(col);
    lic_card_text(core, "musicOS", s->fonts->text_lg, C_STRONG);
    lic_card_text(core, TR(STR_SET_LIC_MUSICOS_BODY), s->fonts->text_sm, C_TEXT);
    lic_card_text(core, TR(STR_SET_LIC_SOURCE_HINT), s->fonts->text_xs, C_DIM);

    /* 2. Third-party components */
    lic_section(col, s->fonts->text_sm, TR(STR_SET_LIC_SEC_THIRD_PARTY));
    lv_obj_t *tp = lic_card(col);
    lv_obj_set_style_pad_row(tp, 12, 0);
    size_t count = sizeof(k_third_party) / sizeof(k_third_party[0]);
    for (size_t i = 0; i < count; i++) {
        lv_obj_t *item = lv_obj_create(tp);
        lv_obj_remove_style_all(item);
        lv_obj_set_size(item, 396, LV_SIZE_CONTENT);
        lv_obj_set_layout(item, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(item, 3, 0);
        if (i + 1 < count) {
            lv_obj_set_style_pad_bottom(item, 10, 0);
            lv_obj_set_style_border_side(item, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_width(item, 1, 0);
            lv_obj_set_style_border_color(item, C_LINE_SOFT, 0);
            lv_obj_set_style_border_opa(item, LV_OPA_COVER, 0);
        }
        lic_card_text(item, k_third_party[i].name, s->fonts->text_sm, C_STRONG);
        lic_card_text(item, k_third_party[i].license, s->fonts->text_xs, C_DIM);
    }

    /* 3. Notices, device license path & trademarks */
    lic_section(col, s->fonts->text_sm, TR(STR_SET_LIC_SEC_NOTICES));
    lv_obj_t *notice = lic_card(col);
    int has_rootfs_lic =
        access("/usr/share/licenses/musicOS/THIRD_PARTY_NOTICES.md", R_OK) == 0;
    lic_card_text(notice,
                  TR(has_rootfs_lic ? STR_SET_LIC_PATH_PRESENT
                                    : STR_SET_LIC_PATH_REPO),
                  s->fonts->text_sm, C_TEXT);
    lic_card_text(notice, TR(STR_SET_LIC_TRADEMARKS), s->fonts->text_xs, C_DIM);
}
