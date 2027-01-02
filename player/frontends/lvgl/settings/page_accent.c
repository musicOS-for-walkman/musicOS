/* settings/page_accent.c - Settings > Display > Accent Color.
 *
 * One row per UiAccent, each with a swatch in the shade the active
 * (dark or light) table would use.  Picking one writes theme.conf and restarts
 * the UI, like the Light Theme switch: widgets copy their colours when they
 * are created.  musicosd is a separate process, so playback carries on.
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/app/app_runtime.h"

#include <stdio.h>

#define SWATCH   32

static const UiStrId k_name_ids[UI_ACCENT_COUNT] = {
    [UI_ACCENT_AMBER] = STR_SET_ACCENT_AMBER,
    [UI_ACCENT_ORANGE] = STR_SET_ACCENT_ORANGE,
    [UI_ACCENT_YELLOW] = STR_SET_ACCENT_YELLOW,
    [UI_ACCENT_GREEN] = STR_SET_ACCENT_GREEN,
    [UI_ACCENT_TEAL] = STR_SET_ACCENT_TEAL,
    [UI_ACCENT_BLUE] = STR_SET_ACCENT_BLUE,
    [UI_ACCENT_VIOLET] = STR_SET_ACCENT_VIOLET,
    [UI_ACCENT_ROSE] = STR_SET_ACCENT_ROSE,
    [UI_ACCENT_CUSTOM] = STR_SET_ACCENT_CUSTOM,
};

int accent_save(SettingsUI *s) {
    char path[320];
    snprintf(path, sizeof(path), "%s/theme.conf", music_config_dir());
    if (ui_theme_save(path) != 0) {
        show_toast(s, TR(STR_SET_TOAST_THEME_ERR));
        return -1;
    }
    show_toast(s, TR(STR_SET_TOAST_ACCENT_OK));
    ui_app_request_restart();
    return 0;
}

static void accent_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || !row) return;
    UiAccent want = (UiAccent)(intptr_t)lv_obj_get_user_data(row);
    UiAccent old = ui_theme_accent();
    if (want == old) return;
    ui_theme_set_accent(want);
    if (accent_save(s) != 0) ui_theme_set_accent(old);
}

int accent_add_row(SettingsUI *s, int y) {
    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_PAGE_ACCENT),
                            NULL, TR(k_name_ids[ui_theme_accent()]), 1,
                            nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_ACCENT);
    if (r.value) lv_obj_set_style_text_color(r.value, C_ACCENT, 0);
    return y;
}

void build_accent(SettingsUI *s) {
    int y = 0;
    for (int i = 0; i < UI_ACCENT_COUNT; i++) {
        int active = i == (int)ui_theme_accent();
        int custom = i == UI_ACCENT_CUSTOM;   /* opens the picker */
        UiRowParams rp = { .title = TR(k_name_ids[i]), .chevron = custom,
                           .indent = SWATCH + 20,
                           .cb = custom ? nav_row_cb : accent_pick_cb,
                           .user = s };
        SettingsRow r = ui_row(s->host, y, s->fonts, &rp);
        y += r.h;
        lv_obj_set_user_data(
            r.row, (void *)(intptr_t)(custom ? (int)PAGE_ACCENT_CUSTOM : i));
        lv_obj_t *dot = ui_obj_new(r.row, UI_MARGIN, (r.h - SWATCH) / 2, SWATCH, SWATCH);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(
            dot, lv_color_hex(ui_theme_accent_rgb((UiAccent)i)), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        if (active) ui_row_mark(&r);
    }
    (void)ui_note(s->host, y, s->fonts, TR(STR_SET_ACCENT_NOTE), C_DIM);
}
