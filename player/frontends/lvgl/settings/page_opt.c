/* page_opt.c - Debug /opt3 storage breakdown and selective reset page. */
#include "frontends/lvgl/settings/internal.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void format_bytes(char *buf, size_t cap, unsigned long long bytes) {
    if (!buf || cap == 0) return;
    if (bytes >= 1024ULL * 1024ULL * 1024ULL)
        snprintf(buf, cap, "%.2f GB",
                 (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024ULL * 1024ULL)
        snprintf(buf, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ULL)
        snprintf(buf, cap, "%.0f KB", (double)bytes / 1024.0);
    else
        snprintf(buf, cap, "%llu B", bytes);
}

static unsigned selected_mask(const SettingsUI *s) {
    unsigned mask = 0;
    if (!s) return 0;
    if (s->pg.opt.sw_cache &&
        lv_obj_has_state(s->pg.opt.sw_cache, LV_STATE_CHECKED))
        mask |= SETTINGS_OPT_RESET_CACHE;
    if (s->pg.opt.sw_library &&
        lv_obj_has_state(s->pg.opt.sw_library, LV_STATE_CHECKED))
        mask |= SETTINGS_OPT_RESET_LIBRARY;
    if (s->pg.opt.sw_addons &&
        lv_obj_has_state(s->pg.opt.sw_addons, LV_STATE_CHECKED))
        mask |= SETTINGS_OPT_RESET_ADDONS;
    if (s->pg.opt.sw_settings &&
        lv_obj_has_state(s->pg.opt.sw_settings, LV_STATE_CHECKED))
        mask |= SETTINGS_OPT_RESET_SETTINGS;
    return mask;
}

static void update_reset_button(SettingsUI *s) {
    if (!s || !s->pg.opt.reset_btn) return;
    ui_button_set(s->pg.opt.reset_btn, NULL, UI_BTN_DANGER, selected_mask(s) == 0);
}

void opt_reset_close_modal(SettingsUI *s) {
    if (!s || !s->opt_reset_modal) return;
    lv_obj_delete(s->opt_reset_modal);
    s->opt_reset_modal = NULL;
}

int opt_reset_modal_active(const SettingsUI *s) {
    return s && s->opt_reset_modal != NULL;
}

int opt_reset_handle_back(SettingsUI *s) {
    if (!s || !s->opt_reset_modal) return 0;
    opt_reset_close_modal(s);
    return 1;
}

static void modal_cancel_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    opt_reset_close_modal(s);
}

static void clear_switches(SettingsUI *s) {
    if (!s) return;
    lv_obj_t *sws[] = {
        s->pg.opt.sw_cache, s->pg.opt.sw_library,
        s->pg.opt.sw_addons, s->pg.opt.sw_settings
    };
    for (int i = 0; i < 4; i++) {
        if (sws[i]) lv_obj_clear_state(sws[i], LV_STATE_CHECKED);
    }
    update_reset_button(s);
}

static void modal_confirm_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    unsigned mask = selected_mask(s);
    opt_reset_close_modal(s);
    if (mask == 0) return;
    if (!s->hooks.opt_reset) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    if (s->hooks.opt_reset(s->hooks.ctx, mask) < 0) {
        show_toast(s, TR(STR_SET_OPT_RESET_ERR));
        return;
    }
    clear_switches(s);
    show_toast(s, TR(STR_SET_OPT_RESET_STARTED));
    if (s->hooks.refresh_opt_usage)
        (void)s->hooks.refresh_opt_usage(s->hooks.ctx);
}

static void show_reset_modal(SettingsUI *s, unsigned mask) {
    if (!s || mask == 0) return;
    opt_reset_close_modal(s);

    char list[384];
    size_t pos = 0;
    list[0] = 0;
    unsigned long long est = 0;
    const struct {
        unsigned bit;
        UiStrId label;
        unsigned long long bytes;
    } items[] = {
        { SETTINGS_OPT_RESET_CACHE, STR_SET_OPT_CACHE, s->opt_usage.cache_bytes },
        { SETTINGS_OPT_RESET_LIBRARY, STR_SET_OPT_LIBRARY, s->opt_usage.library_bytes },
        { SETTINGS_OPT_RESET_ADDONS, STR_SET_OPT_ADDONS, s->opt_usage.addons_bytes },
        { SETTINGS_OPT_RESET_SETTINGS, STR_SET_OPT_SETTINGS, s->opt_usage.settings_bytes },
    };
    for (int i = 0; i < 4; i++) {
        if (!(mask & items[i].bit)) continue;
        char sz[32];
        format_bytes(sz, sizeof(sz), items[i].bytes);
        est += items[i].bytes;
        if (pos < sizeof(list))
            pos += (size_t)snprintf(list + pos, sizeof(list) - pos,
                                    "• %s (%s)\n", TR(items[i].label), sz);
    }
    char est_sz[32], body_text[512];
    format_bytes(est_sz, sizeof(est_sz), est);
    snprintf(body_text, sizeof(body_text), TR(STR_SET_OPT_MODAL_BODY_FMT),
             est_sz, list);

    const UiChoice choices[] = {
        { TR(STR_SET_OPT_MODAL_CONFIRM), UI_BTN_DANGER, modal_confirm_cb, NULL },
        { TR(STR_CANCEL), UI_BTN_OUTLINE, modal_cancel_cb, NULL },
    };
    s->opt_reset_modal = ui_choice_open(
        s->overlay, s->fonts, TR(STR_SET_OPT_MODAL_TITLE), body_text, choices, 2,
        NULL, s);
}

static void switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    update_reset_button(s);
}

static void reset_btn_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    unsigned mask = selected_mask(s);
    if (mask == 0) {
        show_toast(s, TR(STR_SET_OPT_SELECT_NONE));
        return;
    }
    show_reset_modal(s, mask);
}

static void refresh_card_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.refresh_opt_usage) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    if (s->hooks.refresh_opt_usage(s->hooks.ctx) >= 0)
        show_toast(s, TR(STR_SET_OPT_SCANNING));
}

static void set_cat_sub(lv_obj_t *lbl, int ready, unsigned long long bytes,
                        UiStrId desc_id) {
    if (!lbl) return;
    char buf[128];
    if (!ready) {
        snprintf(buf, sizeof(buf), "%s · %s", TR(STR_SET_OPT_SCANNING_SHORT),
                 TR(desc_id));
    } else {
        char sz[32];
        format_bytes(sz, sizeof(sz), bytes);
        snprintf(buf, sizeof(buf), "%s · %s", sz, TR(desc_id));
    }
    ui_label_set_if_changed(lbl, buf);
}

void refresh_opt_storage(SettingsUI *s) {
    if (!s || s->page != PAGE_OPT_STORAGE) return;
    const SettingsOptUsage *u = &s->opt_usage;
    int ready = u->present && u->available;
    char buf[128], used_s[32], total_s[32], free_s[32];

    if (s->pg.opt.summary_title) {
        if (!ready) {
            ui_label_set_if_changed(s->pg.opt.summary_title,
                                    TR(STR_SET_OPT_SCANNING));
        } else {
            format_bytes(used_s, sizeof(used_s), u->used_bytes);
            format_bytes(total_s, sizeof(total_s), u->total_bytes);
            snprintf(buf, sizeof(buf), "%s / %s", used_s, total_s);
            ui_label_set_if_changed(s->pg.opt.summary_title, buf);
        }
    }
    if (s->pg.opt.summary_pct) {
        if (!ready || u->total_bytes == 0) {
            ui_label_set_if_changed(s->pg.opt.summary_pct, "--");
        } else {
            int pct = (int)((u->used_bytes * 100ULL) / u->total_bytes);
            if (pct > 100) pct = 100;
            snprintf(buf, sizeof(buf), "%d%%", pct);
            ui_label_set_if_changed(s->pg.opt.summary_pct, buf);
            lv_obj_set_style_text_color(s->pg.opt.summary_pct,
                                        pct >= 85 ? C_WARN : C_MUTED, 0);
        }
    }
    if (s->pg.opt.usage_bar) {
        int val = 0;
        if (ready && u->total_bytes > 0) {
            val = (int)((u->used_bytes * 1000ULL) / u->total_bytes);
            if (val > 1000) val = 1000;
        }
        lv_bar_set_value(s->pg.opt.usage_bar, val, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s->pg.opt.usage_bar,
                                  val >= 850 ? C_WARN : C_ACCENT,
                                  LV_PART_INDICATOR);
    }
    if (s->pg.opt.summary_sub) {
        if (!ready) {
            ui_label_set_if_changed(s->pg.opt.summary_sub,
                                    TR(STR_SET_OPT_TAP_REFRESH));
        } else {
            format_bytes(free_s, sizeof(free_s), u->free_bytes);
            snprintf(buf, sizeof(buf), TR(STR_SET_OPT_FREE_FMT), free_s,
                     u->root[0] ? u->root : "/opt3");
            ui_label_set_if_changed(s->pg.opt.summary_sub, buf);
        }
    }

    if (s->pg.opt.row_firmware.value) {
        if (ready) format_bytes(buf, sizeof(buf), u->firmware_bytes);
        else snprintf(buf, sizeof(buf), "--");
        ui_label_set_if_changed(s->pg.opt.row_firmware.value, buf);
    }
    if (s->pg.opt.row_system.value) {
        if (ready) format_bytes(buf, sizeof(buf), u->system_bytes);
        else snprintf(buf, sizeof(buf), "--");
        ui_label_set_if_changed(s->pg.opt.row_system.value, buf);
    }

    set_cat_sub(s->pg.opt.row_cache.sub, ready, u->cache_bytes,
                STR_SET_OPT_CACHE_SUB);
    set_cat_sub(s->pg.opt.row_library.sub, ready, u->library_bytes,
                STR_SET_OPT_LIBRARY_SUB);
    set_cat_sub(s->pg.opt.row_addons.sub, ready, u->addons_bytes,
                STR_SET_OPT_ADDONS_SUB);
    set_cat_sub(s->pg.opt.row_settings.sub, ready, u->settings_bytes,
                STR_SET_OPT_SETTINGS_SUB);
#ifdef MUSICOS_HOST
    if (ready && !s->opt_reset_modal && getenv("MUSICOS_OPT_RESET_MODAL"))
        show_reset_modal(s, SETTINGS_OPT_RESET_CACHE |
                            SETTINGS_OPT_RESET_LIBRARY |
                            SETTINGS_OPT_RESET_ADDONS |
                            SETTINGS_OPT_RESET_SETTINGS);
#endif
}

void settings_ui_refresh_opt(SettingsUI *s) {
    if (!s || !s->visible || s->page != PAGE_OPT_STORAGE) return;
    if (s->hooks.get_opt_usage) {
        memset(&s->opt_usage, 0, sizeof(s->opt_usage));
        s->hooks.get_opt_usage(s->hooks.ctx, &s->opt_usage);
    }
    refresh_opt_storage(s);
}

static SettingsRow add_reset_row(SettingsUI *s, int *y, UiStrId title_id,
                                 UiStrId sub_id, lv_obj_t **sw_out) {
    SettingsRow r = add_row(s, y, NULL, TR(title_id), TR(sub_id),
                            NULL, 0, NULL, NULL);
    if (sw_out) *sw_out = settings_make_switch(s, &r, 0, switch_cb);
    return r;
}

void build_opt_storage(SettingsUI *s) {
    if (!s) return;
    if (s->hooks.refresh_opt_usage)
        (void)s->hooks.refresh_opt_usage(s->hooks.ctx);

    int y = 0;
    y = add_section(s, y, TR(STR_SET_OPT_SEC_OVERVIEW));

    lv_obj_t *card = ui_obj_new(s->host, 0, y, UI_SCREEN_W, 118);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    ui_style_pressed(card, C_HOVER);
    lv_obj_add_event_cb(card, refresh_card_cb, LV_EVENT_CLICKED, s);

    s->pg.opt.summary_title = ui_label_new(card, TR(STR_SET_OPT_SCANNING),
                                           s->fonts->text_lg, C_STRONG, 24, 14);
    ui_label_dot(s->pg.opt.summary_title, 340, 34, LV_TEXT_ALIGN_LEFT);

    s->pg.opt.summary_pct = ui_label_new(card, "--", s->fonts->text_lg,
                                         C_MUTED, 368, 14);
    ui_label_dot(s->pg.opt.summary_pct, 88, 34, LV_TEXT_ALIGN_RIGHT);

    s->pg.opt.usage_bar = ui_progress(card, UI_MARGIN, 58, UI_SCREEN_W - 2 * UI_MARGIN, 0);

    s->pg.opt.summary_sub = ui_label_new(card, TR(STR_SET_OPT_TAP_REFRESH),
                                         s->fonts->text_sm, C_DIM, 24, 76);
    ui_label_dot(s->pg.opt.summary_sub, 432, 26, LV_TEXT_ALIGN_LEFT);

    ui_line(card, UI_MARGIN, 117, UI_SCREEN_W - 2 * UI_MARGIN);
    y += 118;

    s->pg.opt.row_firmware = add_row(s, &y, NULL, TR(STR_SET_OPT_FIRMWARE),
                                     TR(STR_SET_OPT_FIRMWARE_SUB), "--", 0,
                                     NULL, NULL);
    s->pg.opt.row_system = add_row(s, &y, NULL, TR(STR_SET_OPT_SYSTEM),
                                   TR(STR_SET_OPT_SYSTEM_SUB), "--", 0,
                                   NULL, NULL);

    y = add_section(s, y, TR(STR_SET_OPT_SEC_RESET));
    s->pg.opt.row_cache = add_reset_row(s, &y, STR_SET_OPT_CACHE,
                                        STR_SET_OPT_CACHE_SUB,
                                        &s->pg.opt.sw_cache);
    s->pg.opt.row_library = add_reset_row(s, &y, STR_SET_OPT_LIBRARY,
                                          STR_SET_OPT_LIBRARY_SUB,
                                          &s->pg.opt.sw_library);
    s->pg.opt.row_addons = add_reset_row(s, &y, STR_SET_OPT_ADDONS,
                                         STR_SET_OPT_ADDONS_SUB,
                                         &s->pg.opt.sw_addons);
    s->pg.opt.row_settings = add_reset_row(s, &y, STR_SET_OPT_SETTINGS,
                                           STR_SET_OPT_SETTINGS_SUB,
                                           &s->pg.opt.sw_settings);

    y = ui_note(s->host, y, s->fonts, TR(STR_SET_OPT_RESET_HINT), C_DIM);
    s->pg.opt.reset_btn = ui_button(s->host, UI_MARGIN, y,
                                    UI_SCREEN_W - 2 * UI_MARGIN, UI_BUTTON_H,
                                    TR(STR_SET_OPT_RESET_BTN), s->fonts->text_md,
                                    UI_BTN_DANGER, reset_btn_cb, s);
    update_reset_button(s);

    /* Bottom scroll padding. */
    (void)ui_obj_new(s->host, 0, y + UI_BUTTON_H, 1, UI_MARGIN);

    refresh_opt_storage(s);
}
