/* settings/page_region.c - Region & Time settings (PAGE_REGION, TZ, TIME).
 *
 * Language selection remains read-only ("简体中文") while full-project i18n is
 * deferred to a dedicated track.  Timezone, 24-hour clock format, manual clock
 * stepping and NTP sync are live and backed by region.* RPCs.
 */
#include "frontends/lvgl/settings/internal.h"
#include "shared/region_config.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static void format_clock_pair(int clock_24h, char *date_buf, size_t dcap,
                              char *time_buf, size_t tcap) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (date_buf && dcap) {
        snprintf(date_buf, dcap, "%04d-%02d-%02d",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    }
    if (time_buf && tcap) {
        if (clock_24h) {
            snprintf(time_buf, tcap, "%02d:%02d:%02d",
                     tm.tm_hour, tm.tm_min, tm.tm_sec);
        } else {
            int h12 = tm.tm_hour % 12;
            if (h12 == 0) h12 = 12;
            snprintf(time_buf, tcap, "%d:%02d %s",
                     h12, tm.tm_min, tm.tm_hour >= 12 ? "PM" : "AM");
        }
    }
}

static void format_ntp_sub(const SettingsRegionStatus *r, char *buf,
                           size_t cap) {
    if (r->ntp_syncing) {
        snprintf(buf, cap, "正在同步网络时间…");
    } else if (r->ntp_error[0]) {
        snprintf(buf, cap, "%s", r->ntp_error);
    } else if (r->ntp_last_ok > 0) {
        time_t t = (time_t)r->ntp_last_ok;
        struct tm tm;
        localtime_r(&t, &tm);
        snprintf(buf, cap, "上次同步 %02d:%02d", tm.tm_hour, tm.tm_min);
    } else {
        snprintf(buf, cap, "需连接 Wi-Fi");
    }
}

static void clock_24h_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.region.clock_24h_sw || s->pg.region.updating) return;
    int on = lv_obj_has_state(s->pg.region.clock_24h_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.region_set || s->hooks.region_set(s->hooks.ctx, NULL, on, -1) < 0) {
        s->pg.region.updating = 1;
        lv_obj_set_state(s->pg.region.clock_24h_sw, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.region.updating = 0;
        show_toast(s, "无法保存时钟格式");
        return;
    }
    s->region.clock_24h = on;
    refresh_region(s);
    show_toast(s, on ? "已切换为 24 小时制" : "已切换为 12 小时制");
}

static void ntp_auto_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.region.ntp_auto_sw || s->pg.region.updating) return;
    int on = lv_obj_has_state(s->pg.region.ntp_auto_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.region_set || s->hooks.region_set(s->hooks.ctx, NULL, -1, on) < 0) {
        s->pg.region.updating = 1;
        lv_obj_set_state(s->pg.region.ntp_auto_sw, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.region.updating = 0;
        show_toast(s, "无法保存自动对时设置");
        return;
    }
    s->region.ntp_auto = on;
    show_toast(s, on ? "已开启联网自动对时" : "已关闭联网自动对时");
}

static void ntp_sync_now_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    if (s->region.ntp_syncing) {
        show_toast(s, "正在同步网络时间…");
        return;
    }
    if (!s->hooks.region_ntp_sync || s->hooks.region_ntp_sync(s->hooks.ctx) < 0) {
        show_toast(s, "无法启动网络对时");
        return;
    }
    s->region.ntp_syncing = 1;
    s->region.ntp_error[0] = 0;
    refresh_region(s);
    show_toast(s, "已开始网络对时…");
}

static void open_time_editor_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    s->region_edit_tm[0] = tm.tm_year + 1900;
    if (s->region_edit_tm[0] < 2020) s->region_edit_tm[0] = 2026;
    if (s->region_edit_tm[0] > 2099) s->region_edit_tm[0] = 2099;
    s->region_edit_tm[1] = tm.tm_mon + 1;
    s->region_edit_tm[2] = tm.tm_mday;
    s->region_edit_tm[3] = tm.tm_hour;
    s->region_edit_tm[4] = tm.tm_min;
    nav_row_cb(e);
}

void build_region(SettingsUI *s) {
    int y = 12;
    const int rh = 92;
    SettingsNvpInfo nvp;
    nvp_read_info(&nvp);

    const char *tz = s->region.timezone[0] ? s->region.timezone : "Asia/Shanghai";

    y = add_section(s, y, "语言与地区");
    add_row(s, y, 84, NULL, "系统语言", NULL, "简体中文",
            0, NULL, NULL);
    y += 84;
    add_row(s, y, 84, NULL, "出厂区域", NULL, nvp.region,
            0, NULL, NULL);
    y += 84 + 16;

    y = add_section(s, y, "时间与时钟");
    char date_buf[32], time_buf[32];
    format_clock_pair(s->region.clock_24h, date_buf, sizeof(date_buf),
                      time_buf, sizeof(time_buf));
    s->pg.region.clock_row = add_row(s, y, rh, NULL, "当前时间", date_buf,
                                     time_buf, 0, NULL, NULL);
    y += rh;

    s->pg.region.tz_row = add_row(s, y, rh, NULL, "时区", tz,
                                  region_tz_label(tz), 1, nav_row_cb, s);
    lv_obj_set_user_data(s->pg.region.tz_row.row, (void *)(intptr_t)PAGE_REGION_TZ);
    y += rh;

    SettingsRow c24 = add_row(s, y, 84, NULL, "24 小时制",
                              NULL, NULL, 0, NULL, NULL);
    s->pg.region.clock_24h_sw =
        settings_make_switch(s, &c24, s->region.clock_24h, clock_24h_switch_cb);
    y += 84;

    SettingsRow manual = add_row(s, y, 84, NULL, "手动设置时间",
                                 NULL, NULL, 1,
                                 open_time_editor_cb, s);
    lv_obj_set_user_data(manual.row, (void *)(intptr_t)PAGE_REGION_TIME);
    y += 84 + 16;

    y = add_section(s, y, "网络对时");
    SettingsRow nauto = add_row(s, y, 84, NULL, "联网自动对时",
                                NULL, NULL, 0,
                                NULL, NULL);
    s->pg.region.ntp_auto_sw =
        settings_make_switch(s, &nauto, s->region.ntp_auto, ntp_auto_switch_cb);
    y += rh;

    char ntp_sub[128];
    format_ntp_sub(&s->region, ntp_sub, sizeof(ntp_sub));
    s->pg.region.ntp_row = add_row(s, y, rh, NULL, "立即同步时间", ntp_sub,
                                   s->region.ntp_syncing ? "同步中" : "同步",
                                   0, ntp_sync_now_cb, s);
    y += rh + 24;

    ui_obj_new(s->host, 0, y, 1, 16);
}

void refresh_region(SettingsUI *s) {
    if (!s || s->page != PAGE_REGION) return;
    char date_buf[32], time_buf[32];
    format_clock_pair(s->region.clock_24h, date_buf, sizeof(date_buf),
                      time_buf, sizeof(time_buf));
    if (s->pg.region.clock_row.sub)
        ui_label_set_if_changed(s->pg.region.clock_row.sub, date_buf);
    if (s->pg.region.clock_row.value)
        ui_label_set_if_changed(s->pg.region.clock_row.value, time_buf);

    const char *tz = s->region.timezone[0] ? s->region.timezone : "Asia/Shanghai";
    if (s->pg.region.tz_row.sub)
        ui_label_set_if_changed(s->pg.region.tz_row.sub, tz);
    if (s->pg.region.tz_row.value)
        ui_label_set_if_changed(s->pg.region.tz_row.value, region_tz_label(tz));

    char ntp_sub[128];
    format_ntp_sub(&s->region, ntp_sub, sizeof(ntp_sub));
    if (s->pg.region.ntp_row.sub)
        ui_label_set_if_changed(s->pg.region.ntp_row.sub, ntp_sub);
    if (s->pg.region.ntp_row.value)
        ui_label_set_if_changed(s->pg.region.ntp_row.value,
                                s->region.ntp_syncing ? "同步中" : "同步");

    s->pg.region.updating = 1;
    if (s->pg.region.clock_24h_sw)
        lv_obj_set_state(s->pg.region.clock_24h_sw, LV_STATE_CHECKED,
                         s->region.clock_24h ? 1 : 0);
    if (s->pg.region.ntp_auto_sw)
        lv_obj_set_state(s->pg.region.ntp_auto_sw, LV_STATE_CHECKED,
                         s->region.ntp_auto ? 1 : 0);
    s->pg.region.updating = 0;
}

/* ---- PAGE_REGION_TZ -------------------------------------------------- */

static void tz_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    int count = 0;
    const RegionTzEntry *list = region_tz_list(&count);
    if (!s || idx < 0 || idx >= count) return;
    if (!s->hooks.region_set ||
        s->hooks.region_set(s->hooks.ctx, list[idx].iana, -1, -1) < 0) {
        show_toast(s, "无法保存时区设置");
        return;
    }
    snprintf(s->region.timezone, sizeof(s->region.timezone), "%s",
             list[idx].iana);
    show_toast(s, "已切换时区");
    settings_build_page(s);
}

void build_region_tz(SettingsUI *s) {
    int y = 12;
    const int rh = 86;
    const char *cur = s->region.timezone[0] ? s->region.timezone : "Asia/Shanghai";
    int count = 0;
    const RegionTzEntry *list = region_tz_list(&count);

    y = add_section(s, y, "常用时区");
    for (int i = 0; i < count; i++) {
        int active = strcmp(cur, list[i].iana) == 0;
        char val[32];
        snprintf(val, sizeof(val), "%s%s", active ? "✓ " : "", list[i].offset);
        SettingsRow r = add_row(s, y, rh, NULL, list[i].label, list[i].iana,
                                val, 0, tz_pick_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        if (active && r.value)
            lv_obj_set_style_text_color(r.value, C_ACCENT, 0);
        y += rh;
    }
    ui_obj_new(s->host, 0, y, 1, 24);
}

/* ---- PAGE_REGION_TIME ------------------------------------------------ */

static int days_in_month(int year, int month) {
    static const int k_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12) return 31;
    int d = k_days[month - 1];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)))
        d = 29;
    return d;
}

static void time_edit_refresh_labels(SettingsUI *s) {
    int maxd = days_in_month(s->region_edit_tm[0], s->region_edit_tm[1]);
    if (s->region_edit_tm[2] > maxd) s->region_edit_tm[2] = maxd;
    if (s->pg.region.time_preview) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d   %02d:%02d",
                 s->region_edit_tm[0], s->region_edit_tm[1],
                 s->region_edit_tm[2], s->region_edit_tm[3],
                 s->region_edit_tm[4]);
        ui_label_set_if_changed(s->pg.region.time_preview, buf);
    }
    static const char *const k_fmts[5] = { "%04d", "%02d", "%02d", "%02d", "%02d" };
    for (int i = 0; i < 5; i++) {
        if (!s->pg.region.time_vals[i]) continue;
        char b[16];
        snprintf(b, sizeof(b), k_fmts[i], s->region_edit_tm[i]);
        ui_label_set_if_changed(s->pg.region.time_vals[i], b);
    }
}

static void time_step_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *btn = lv_event_get_current_target_obj(e);
    int code = (int)(intptr_t)lv_obj_get_user_data(btn);
    int field = code >> 1;
    int delta = (code & 1) ? +1 : -1;
    if (!s || field < 0 || field >= 5) return;

    int *t = s->region_edit_tm;
    if (field == 0) {
        t[0] += delta;
        if (t[0] < 2020) t[0] = 2020;
        if (t[0] > 2099) t[0] = 2099;
    } else if (field == 1) {
        t[1] += delta;
        if (t[1] < 1) t[1] = 12;
        if (t[1] > 12) t[1] = 1;
    } else if (field == 2) {
        int maxd = days_in_month(t[0], t[1]);
        t[2] += delta;
        if (t[2] < 1) t[2] = maxd;
        if (t[2] > maxd) t[2] = 1;
    } else if (field == 3) {
        t[3] = (t[3] + delta + 24) % 24;
    } else if (field == 4) {
        t[4] = (t[4] + delta + 60) % 60;
    }
    time_edit_refresh_labels(s);
}

static void time_apply_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = s->region_edit_tm[0] - 1900;
    tm.tm_mon = s->region_edit_tm[1] - 1;
    tm.tm_mday = s->region_edit_tm[2];
    tm.tm_hour = s->region_edit_tm[3];
    tm.tm_min = s->region_edit_tm[4];
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    time_t epoch = mktime(&tm);
    if (epoch <= 0 || !s->hooks.region_set_time ||
        s->hooks.region_set_time(s->hooks.ctx, (long long)epoch) < 0) {
#ifdef MUSICOS_HOST
        show_toast(s, "仅设备可用");
#else
        show_toast(s, "设置系统时间失败");
#endif
        return;
    }
    show_toast(s, "已更新系统时间");
    settings_ui_back(s);
}

void build_region_time(SettingsUI *s) {
    if (s->region_edit_tm[0] < 2020) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        s->region_edit_tm[0] = tm.tm_year + 1900;
        if (s->region_edit_tm[0] < 2020) s->region_edit_tm[0] = 2026;
        s->region_edit_tm[1] = tm.tm_mon + 1;
        s->region_edit_tm[2] = tm.tm_mday;
        s->region_edit_tm[3] = tm.tm_hour;
        s->region_edit_tm[4] = tm.tm_min;
    }

    int y = 16;
    lv_obj_t *card = ui_obj_new(s->host, 24, y, UI_SCREEN_W - 48, 80);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);
    s->pg.region.time_preview =
        ui_label_new(card, "", s->fonts->text_lg, C_ACCENT, 0, 24);
    lv_obj_set_width(s->pg.region.time_preview, UI_SCREEN_W - 48);
    lv_obj_set_style_text_align(s->pg.region.time_preview, LV_TEXT_ALIGN_CENTER, 0);
    y += 96;

    static const char *const k_names[5] = { "年", "月", "日", "时", "分" };
    const int rh = 76;
    for (int i = 0; i < 5; i++) {
        SettingsRow r = add_row(s, y, rh, NULL, k_names[i], NULL, NULL, 0,
                                NULL, NULL);
        lv_obj_t *bminus = ui_button(r.row, 210, 14, 68, 48, "−",
                                     s->fonts->text_lg, UI_BTN_OUTLINE,
                                     time_step_cb, s);
        lv_obj_set_user_data(bminus, (void *)(intptr_t)((i << 1) | 0));

        lv_obj_t *val = ui_label_new(r.row, "", s->fonts->text_lg, C_STRONG,
                                     286, 22);
        lv_obj_set_width(val, 92);
        lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_CENTER, 0);
        s->pg.region.time_vals[i] = val;

        lv_obj_t *bplus = ui_button(r.row, 386, 14, 68, 48, "+",
                                    s->fonts->text_lg, UI_BTN_OUTLINE,
                                    time_step_cb, s);
        lv_obj_set_user_data(bplus, (void *)(intptr_t)((i << 1) | 1));
        y += rh;
    }

    y += 20;
    ui_button(s->host, 24, y, UI_SCREEN_W - 48, 60, "应用时间",
              s->fonts->text_base, UI_BTN_ACCENT, time_apply_cb, s);
    y += 84;
    ui_obj_new(s->host, 0, y, 1, 16);
    time_edit_refresh_labels(s);
}
