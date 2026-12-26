/* settings/page_cal.c - in-device DAC volume-step calibration.
 *
 * The CXD3778GF volume table has no public dB-per-step mapping.  This page
 * measures it by ear without an ADC:
 *
 *   - a synthetic 1 kHz tone runs through the normal audio engine;
 *   - A is a reference master-volume step with 0 dB PCM trim;
 *   - B is a 20-step-higher master step, attenuated by an exact PCM trim;
 *   - the user adjusts the trim until A and B are equally loud;
 *   - four anchors (40..120) are integrated into a 121-point curve and saved.
 *
 * The PCM trim is the ruler (it is exact in dB); the unknown is the DAC
 * table's own curve.  Steps below 40 are extrapolated by ui_volume_cal_build(),
 * which the objective line-in sweep can replace later.
 *
 * Entry: Settings > 声音 > 音量步进校准.
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/log.h"

#include <stdio.h>
#include <string.h>

#define CAL_ROW_H 88
#define CAL_TRIM_ROW_H 64

static int cal_a_step(const SettingsCal *c) {
    int step = VOLUME_CAL_ANCHOR_BASE + c->anchor * VOLUME_CAL_ANCHOR_STEP;
    if (step > 120) step = 120;
    return step;
}

static int cal_b_step(const SettingsCal *c) {
    int step = cal_a_step(c) + VOLUME_CAL_ANCHOR_STEP;
    if (step > 120) step = 120;
    return step;
}

static void cal_apply_a(SettingsUI *s) {
    SettingsCal *c = &s->cal;
    c->b_active = 0;
    ui_audio_cal_set_step(cal_a_step(c));
    ui_audio_cal_set_trim_db(0.0);
}

static void cal_apply_b(SettingsUI *s) {
    SettingsCal *c = &s->cal;
    c->b_active = 1;
    ui_audio_cal_set_step(cal_b_step(c));
    ui_audio_cal_set_trim_db(-c->trim_db);
}

static void cal_refresh_labels(SettingsUI *s) {
    SettingsCal *c = &s->cal;
    char buf[96];

    for (int r = 0; r < VOLUME_CAL_ROUTE_COUNT; r++) {
        if (!c->route_rows[r].value) continue;
        VolumeCalCurve curve;
        int saved = ui_volume_cal_load((VolumeCalRoute)r, &curve) == 0;
        const char *v = "";
        if (c->route == r) v = saved ? "已选·已存" : "已选";
        else if (saved) v = "已标定";
        ui_label_set_if_changed(c->route_rows[r].value, v);
    }

    if (c->start_row.value) {
        const char *v = "开始";
        if (c->active) v = "停止";
        else if (c->complete) v = "已完成";
        ui_label_set_if_changed(c->start_row.value, v);
    }
    if (c->a_row.value) {
        snprintf(buf, sizeof(buf), "%d", cal_a_step(c));
        ui_label_set_if_changed(c->a_row.value, buf);
    }
    if (c->b_row.value) {
        if (c->anchor >= VOLUME_CAL_ANCHOR_COUNT) {
            snprintf(buf, sizeof(buf), "—");
        } else {
            snprintf(buf, sizeof(buf), "%d", cal_b_step(c));
        }
        ui_label_set_if_changed(c->b_row.value, buf);
    }
    if (c->trim_row.value) {
        snprintf(buf, sizeof(buf), "%.1f dB", c->trim_db);
        ui_label_set_if_changed(c->trim_row.value, buf);
    }
    if (c->match_row.value) {
        if (c->complete) snprintf(buf, sizeof(buf), "完成");
        else snprintf(buf, sizeof(buf), "%d/%d", c->anchor,
                      VOLUME_CAL_ANCHOR_COUNT);
        ui_label_set_if_changed(c->match_row.value, buf);
    }
    if (c->save_row.value) {
        const char *v = "未完成";
        if (c->saved) v = "已保存";
        else if (c->complete) v = "可保存";
        ui_label_set_if_changed(c->save_row.value, v);
    }
    if (c->status) {
        if (c->complete)
            snprintf(buf, sizeof(buf),
                     "已完成 4 组，点击保存写入 %s 曲线。",
                     ui_volume_cal_route_name((VolumeCalRoute)c->route));
        else if (c->active)
            snprintf(buf, sizeof(buf),
                     "第 %d/%d 组：切换 A / B，调 B 衰减至响度一致。",
                     c->anchor + 1, VOLUME_CAL_ANCHOR_COUNT);
        else
            snprintf(buf, sizeof(buf),
                     "选择输出后开始，持续播放 1 kHz 测试音。");
        ui_label_set_if_changed(c->status, buf);
    }
}

static void cal_route_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    int route = (int)(intptr_t)lv_obj_get_user_data(row);
    if (!s || route < 0 || route >= VOLUME_CAL_ROUTE_COUNT) return;
    SettingsCal *c = &s->cal;
    if (c->active) {
        ui_audio_cal_stop();
        c->active = 0;
    }
    c->route = route;
    c->anchor = 0;
    c->complete = 0;
    c->saved = 0;
    c->trim_db = 10.0;
    memset(c->deltas, 0, sizeof(c->deltas));
    cal_refresh_labels(s);
    char msg[64];
    snprintf(msg, sizeof(msg), "已选择 %s",
             ui_volume_cal_route_name((VolumeCalRoute)route));
    show_toast(s, msg);
}

static void cal_start_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    SettingsCal *c = &s->cal;

    if (c->active) {
        ui_audio_cal_stop();
        c->active = 0;
        cal_refresh_labels(s);
        show_toast(s, "测试音已停止");
        return;
    }

#ifdef MUSICOS_HOST
    /* The desktop build has no CXD3778GF volume table; keep it a layout
     * preview instead of starting a tone that can never be matched. */
    show_toast(s, "仅设备可用");
    return;
#endif

    if (ui_audio_external_output_active()) {
        show_toast(s, "USB DAC 模式占用输出，无法校准");
        return;
    }
    if (strstr(ui_audio_pcm_device(), "bluealsa")) {
        show_toast(s, "蓝牙输出中，无法校准本机 DAC");
        return;
    }

    if (!ui_audio_cal_ready()) {
        show_toast(s, "硬件音量表不可用，无法校准");
        return;
    }

    c->anchor = 0;
    c->complete = 0;
    c->saved = 0;
    c->trim_db = 10.0;
    c->b_active = 0;
    memset(c->deltas, 0, sizeof(c->deltas));

    /* Arm a safe starting step before the stream exists: prepare() will apply
     * it instead of the saved user volume. */
    ui_audio_cal_set_step(VOLUME_CAL_ANCHOR_BASE);
    if (ui_audio_cal_start() != 0) {
        ui_audio_cal_set_step(-1);
        show_toast(s, "无法启动测试音");
        return;
    }
    if (!ui_audio_cal_hw_available()) {
        ui_audio_cal_stop();
        ui_audio_cal_set_step(-1);
        show_toast(s, "硬件音量表不可用");
        return;
    }

    c->active = 1;
    cal_apply_a(s);
    cal_refresh_labels(s);
    show_toast(s, "测试音开始：先调 B 衰减到与 A 一致");
}

static void cal_a_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    if (!s->cal.active) {
        show_toast(s, "请先开始测试音");
        return;
    }
    cal_apply_a(s);
    cal_refresh_labels(s);
}

static void cal_b_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    if (!s->cal.active) {
        show_toast(s, "请先开始测试音");
        return;
    }
    cal_apply_b(s);
    cal_refresh_labels(s);
}

static void cal_trim_cb(lv_event_t *e) {
    static const double k_delta[] = { -1.0, -0.1, 0.1, 1.0 };
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    if (!s || idx < 0 || idx >= (int)(sizeof(k_delta) / sizeof(k_delta[0])))
        return;
    SettingsCal *c = &s->cal;
    c->trim_db += k_delta[idx];
    if (c->trim_db < -12.0) c->trim_db = -12.0;
    if (c->trim_db > 30.0) c->trim_db = 30.0;
    if (c->active && c->b_active)
        ui_audio_cal_set_trim_db(-c->trim_db);
    cal_refresh_labels(s);
}

static void cal_match_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    SettingsCal *c = &s->cal;

    if (!c->active || c->complete) {
        show_toast(s, "请先开始一组测试");
        return;
    }

    c->deltas[c->anchor] = c->trim_db;
    c->anchor++;

    if (c->anchor >= VOLUME_CAL_ANCHOR_COUNT) {
        if (ui_volume_cal_build(c->deltas, VOLUME_CAL_ANCHOR_COUNT,
                             VOLUME_CAL_ANCHOR_BASE,
                             VOLUME_CAL_ANCHOR_STEP, &c->curve) != 0) {
            show_toast(s, "曲线计算失败，请重来");
            c->anchor = 0;
            memset(c->deltas, 0, sizeof(c->deltas));
            cal_refresh_labels(s);
            return;
        }
        c->complete = 1;
        ui_audio_cal_stop();
        c->active = 0;
        cal_refresh_labels(s);
        show_toast(s, "4 组完成：点击保存");
        return;
    }

    c->trim_db = 10.0;
    cal_apply_a(s);
    cal_refresh_labels(s);
    show_toast(s, "已记录，开始下一组");
}

static void cal_save_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    SettingsCal *c = &s->cal;
    if (!c->complete) {
        show_toast(s, "先完成 4 组测量");
        return;
    }
    if (ui_volume_cal_save((VolumeCalRoute)c->route, &c->curve) != 0) {
        show_toast(s, "保存失败");
        return;
    }
    c->saved = 1;
    cal_refresh_labels(s);
    show_toast(s, "已保存标定曲线");
}

static void add_trim_row(SettingsUI *s, int y, int idx, const char *title) {
    SettingsCal *c = &s->cal;
    (void)c;
    SettingsRow r = add_row(s, y, CAL_TRIM_ROW_H, NULL, title, NULL, NULL, 0,
                            cal_trim_cb, s);
    if (r.row) lv_obj_set_user_data(r.row, (void *)(intptr_t)idx);
}

void build_cal(SettingsUI *s) {
    if (!s) return;
    SettingsCal *c = &s->cal;
    if (c->route < 0 || c->route >= VOLUME_CAL_ROUTE_COUNT) c->route = 0;
    if (c->trim_db <= 0.0) c->trim_db = 10.0;

    int y = 12;
    y = add_section(s, y, "标定对象");

    for (int r = 0; r < VOLUME_CAL_ROUTE_COUNT; r++) {
        char sub[64];
        int high = (r == VOLUME_CAL_ROUTE_SE_HG ||
                    r == VOLUME_CAL_ROUTE_BTL_100);
        snprintf(sub, sizeof(sub), "DAC 表 %s · %s",
                 ui_volume_cal_route_key((VolumeCalRoute)r),
                 high ? "高增益" : "正常增益");
        SettingsRow row = add_row(s, y, CAL_ROW_H, LV_SYMBOL_AUDIO,
                                  ui_volume_cal_route_name((VolumeCalRoute)r),
                                  sub, "", 0, cal_route_cb, s);
        if (row.row) lv_obj_set_user_data(row.row, (void *)(intptr_t)r);
        c->route_rows[r] = row;
        y += CAL_ROW_H;
    }

    y = add_section(s, y + 8, "说明");
    lv_obj_t *hint = ui_label_new(
        s->host,
        "1. 选择与当前耳机一致的输出，开始播放 1 kHz 测试音。\n"
        "2. 切换 A / B 并调 B 衰减至响度一致，点“匹配完成”。\n"
        "3. 完成 4 组后保存。请勿在高音量下佩戴。",
        s->fonts->text_base, C_DIM, 24, y + 4);
    lv_obj_set_width(hint, 432);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(hint, 6, 0);
    c->hint = hint;
    y += 148;

    c->start_row = add_row(s, y, CAL_ROW_H, LV_SYMBOL_PLAY, "测试音",
                           NULL, "开始", 0,
                           cal_start_cb, s);
    y += CAL_ROW_H + 8;

    c->a_row = add_row(s, y, CAL_ROW_H, LV_SYMBOL_AUDIO, "A（参考）",
                       "PCM 0 dB", "", 0, cal_a_cb, s);
    y += CAL_ROW_H;
    c->b_row = add_row(s, y, CAL_ROW_H, LV_SYMBOL_AUDIO, "B（对比）",
                       "+20 步 + 衰减", "", 0, cal_b_cb, s);
    y += CAL_ROW_H + 8;

    c->trim_row = add_row(s, y, CAL_TRIM_ROW_H, NULL, "B 衰减", NULL, "10.0 dB",
                          0, NULL, NULL);
    y += CAL_TRIM_ROW_H;
    add_trim_row(s, y, 0, "−1.0 dB"); y += CAL_TRIM_ROW_H;
    add_trim_row(s, y, 1, "−0.1 dB"); y += CAL_TRIM_ROW_H;
    add_trim_row(s, y, 2, "+0.1 dB"); y += CAL_TRIM_ROW_H;
    add_trim_row(s, y, 3, "+1.0 dB"); y += CAL_TRIM_ROW_H + 8;

    c->match_row = add_row(s, y, CAL_ROW_H, LV_SYMBOL_OK, "匹配完成",
                           NULL, "", 0, cal_match_cb, s);
    y += CAL_ROW_H;
    c->save_row = add_row(s, y, CAL_ROW_H, LV_SYMBOL_SAVE, "保存标定",
                          NULL, "", 0,
                          cal_save_cb, s);
    y += CAL_ROW_H + 12;

    c->status = ui_label_new(s->host, "", s->fonts->text_base, C_MUTED, 24, y);
    lv_obj_set_width(c->status, 432);
    lv_label_set_long_mode(c->status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(c->status, 4, 0);

    cal_refresh_labels(s);
}

void refresh_cal(SettingsUI *s) {
    if (s) cal_refresh_labels(s);
}

void cal_page_reset(SettingsUI *s) {
    if (!s) return;
    SettingsCal *c = &s->cal;
    if (c->active) ui_audio_cal_stop();
    int route = c->route;
    memset(c, 0, sizeof(*c));
    if (route >= 0 && route < VOLUME_CAL_ROUTE_COUNT) c->route = route;
    c->trim_db = 10.0;
}
