#include "frontends/lvgl/btsink/internal.h"
#include "frontends/lvgl/app/app_runtime.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* shared bits                                                         */
/* ------------------------------------------------------------------ */

static lv_obj_t *sink_card(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, C_ELEV, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 8, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, C_LINE, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    return o;
}

static lv_obj_t *icon_box(BtSinkUI *u, const char *symbol, lv_color_t color) {
    lv_obj_t *box = ui_obj_new(u->body, 192, 86, 96, 96);
    lv_obj_set_style_bg_color(box, C_ELEV, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, C_LINE, 0);
    lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_t *icon = ui_label_new(box, symbol, u->fonts->icon_3xl, color, 0, 0);
    lv_obj_center(icon);
    return box;
}

static void centered_label(BtSinkUI *u, const char *text, const lv_font_t *font,
                           lv_color_t color, int y, int h) {
    lv_obj_t *l = ui_label_new(u->body, text, font, color, 24, y);
    btsink_label_wrap(l, 432, h, LV_TEXT_ALIGN_CENTER);
}

/* ------------------------------------------------------------------ */
/* idle / unavailable / fault                                          */
/* ------------------------------------------------------------------ */

void btsink_build_idle(BtSinkUI *u) {
    icon_box(u, LV_SYMBOL_BLUETOOTH, C_DIM);
    centered_label(u, "蓝牙接收未启用", u->fonts->text_lg, C_STRONG, 218, 40);
    centered_label(u, "将本机作为蓝牙音箱使用",
                   u->fonts->text_sm, C_DIM, 266, 36);

    ui_button(u->body, 120, 356, 240, 56, "启用蓝牙接收",
              u->fonts->text_base, UI_BTN_ACCENT, btsink_activate_cb, u);
    ui_button(u->body, 120, 428, 240, 48, "关闭",
              u->fonts->text_base, UI_BTN_OUTLINE, btsink_close_cb, u);
}

void btsink_build_unavailable(BtSinkUI *u) {
    icon_box(u, LV_SYMBOL_WARNING, C_DIM);
    centered_label(u, "蓝牙接收不可用", u->fonts->text_lg, C_STRONG, 218, 40);
    const char *reason = u->unavailable_reason[0]
                             ? u->unavailable_reason
                             : "当前设备不支持蓝牙接收";
    lv_obj_t *why = ui_label_new(u->body, reason, u->fonts->text_xs, C_DIM, 40, 276);
    btsink_label_wrap(why, 400, 72, LV_TEXT_ALIGN_CENTER);

    ui_button(u->body, 120, 380, 240, 48, "关闭",
              u->fonts->text_base, UI_BTN_OUTLINE, btsink_close_cb, u);
}

void btsink_build_error(BtSinkUI *u) {
    icon_box(u, LV_SYMBOL_WARNING, C_WARN);
    centered_label(u, "蓝牙接收不可用", u->fonts->text_lg, C_STRONG, 218, 40);

    lv_obj_t *why = ui_label_new(u->body,
        u->status.error[0] ? u->status.error : "蓝牙接收服务未就绪",
        u->fonts->text_sm, C_DIM, 24, 266);
    btsink_label_wrap(why, 432, 88, LV_TEXT_ALIGN_CENTER);

    ui_button(u->body, 120, 392, 240, 56, "重试",
              u->fonts->text_base, UI_BTN_ACCENT, btsink_activate_cb, u);
    ui_button(u->body, 120, 464, 240, 48, "关闭",
              u->fonts->text_base, UI_BTN_OUTLINE, btsink_close_cb, u);
}

void btsink_build_disconnected(BtSinkUI *u) {
    icon_box(u, LV_SYMBOL_BLUETOOTH, C_DIM);
    centered_label(u, "连接已断开", u->fonts->text_lg, C_STRONG, 218, 40);

    char sub[160];
    snprintf(sub, sizeof(sub), "%s 断开了连接",
             u->status.device[0] ? u->status.device : "对端设备");
    centered_label(u, sub, u->fonts->text_sm, C_DIM, 262, 32);

    if (u->status.error[0]) {
        lv_obj_t *why = ui_label_new(u->body, u->status.error,
                                     u->fonts->text_xs, C_DIM, 40, 300);
        btsink_label_wrap(why, 400, 48, LV_TEXT_ALIGN_CENTER);
    }

    ui_button(u->body, 120, 376, 240, 56, "重新等待",
              u->fonts->text_base, UI_BTN_ACCENT, btsink_activate_cb, u);
    ui_button(u->body, 120, 448, 240, 48, "关闭",
              u->fonts->text_base, UI_BTN_OUTLINE, btsink_close_cb, u);
}

/* ------------------------------------------------------------------ */
/* waiting: embedded pairing/connection surface                       */
/* ------------------------------------------------------------------ */

void btsink_build_waiting(BtSinkUI *u) {
    BtSinkStatus *st = &u->status;
    int y = 16;

    lv_obj_t *card = sink_card(u->body, 24, y, 432, 150);
    lv_obj_t *icon = ui_label_new(card, LV_SYMBOL_BLUETOOTH,
                                  u->fonts->icon_3xl, C_ACCENT, 22, 24);
    (void)icon;
    lv_obj_t *title = ui_label_new(card, "等待设备连接", u->fonts->text_lg,
                                   C_STRONG, 96, 26);
    ui_label_dot(title, 300, 32, LV_TEXT_ALIGN_LEFT);

    char name[96];
    snprintf(name, sizeof(name), "本机名称  %s",
             st->adapter_name[0] ? st->adapter_name : "musicOS");
    ui_label_new(card, name, u->fonts->text_sm, C_DIM, 96, 64);
    ui_label_new(card,
        st->discoverable ? "可被发现 · 等待对方发起连接"
                         : "当前不可被发现 · 请在手机侧重试",
        u->fonts->text_xs, st->discoverable ? C_ACCENT : C_WARN, 96, 94);
    y += 166;

    lv_obj_t *hint = ui_label_new(u->body,
        "在手机或电脑的蓝牙设置中选择本机",
        u->fonts->text_xs, C_DIM, 24, y);
    btsink_label_wrap(hint, 432, 28, LV_TEXT_ALIGN_LEFT);
    y += 40;

    ui_label_new(u->body, "已配对设备", u->fonts->text_sm, C_DIM, 24, y);
    y += 36;

    if (st->peer_count == 0) {
        lv_obj_t *none = ui_label_new(u->body,
            "暂无已配对设备",
            u->fonts->text_xs, C_DIM, 24, y);
        btsink_label_wrap(none, 432, 28, LV_TEXT_ALIGN_LEFT);
        y += 40;
    } else {
        for (int i = 0; i < st->peer_count && i < BT_SINK_MAX_PEERS; i++) {
            BtSinkPeer *p = &st->peers[i];
            lv_obj_t *row = ui_obj_new(u->body, 0, y, UI_SCREEN_W, 84);
            lv_obj_t *n = ui_label_new(row, p->name[0] ? p->name : "蓝牙设备",
                                       u->fonts->text_base, C_STRONG, 24, 12);
            ui_label_dot(n, 300, 26, LV_TEXT_ALIGN_LEFT);
            ui_label_new(row, p->address, u->fonts->text_xs, C_DIM, 24, 44);
            if (p->connected)
                ui_label_new(row, "已连接", u->fonts->text_xs, C_ACCENT, 288, 44);
            lv_obj_t *forget = ui_button(row, 344, 22, 100, 40, "忘记",
                                         u->fonts->text_sm, UI_BTN_OUTLINE,
                                         btsink_forget_cb, u);
            snprintf(u->peer_addr[i], sizeof(u->peer_addr[i]), "%s", p->address);
            lv_obj_set_user_data(forget, u->peer_addr[i]);
            btsink_add_line(u->body, y + 83);
            y += 84;
        }
    }

    if (!st->transport_ready || !st->bluealsa_present || !st->endpoint_ready) {
        lv_obj_t *note = ui_label_new(u->body, "蓝牙接收服务未就绪",
                                      u->fonts->text_xs, C_WARN, 24, y + 12);
        btsink_label_wrap(note, 432, 28, LV_TEXT_ALIGN_LEFT);
    }
}

/* ------------------------------------------------------------------ */
/* connecting                                                          */
/* ------------------------------------------------------------------ */

void btsink_build_connecting(BtSinkUI *u) {
    lv_obj_t *sp = lv_spinner_create(u->body);
    lv_obj_set_pos(sp, 204, 78);
    lv_obj_set_size(sp, 72, 72);
    lv_spinner_set_anim_params(sp, 1200, 90);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(sp, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(sp, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, LV_PART_MAIN);

    centered_label(u, "正在建立接收连接", u->fonts->text_lg, C_STRONG, 188, 40);
    centered_label(u,
        u->status.device[0] ? u->status.device : "对方的蓝牙设备",
        u->fonts->text_sm, C_DIM, 226, 30);

    const char *steps[3] = {
        "对方发起连接",
        "协商音频编码",
        "打开本机耳机输出"
    };
    int ys[3] = { 306, 358, 410 };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *dot = ui_obj_new(u->body, 60, ys[i] + 12, 8, 8);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, i < 1 ? C_ACCENT : C_TRACK, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        ui_label_new(u->body, steps[i], u->fonts->text_base,
                     i < 1 ? C_TEXT : C_DIM, 84, ys[i]);
    }
}

/* ------------------------------------------------------------------ */
/* streaming dashboard                                                 */
/* ------------------------------------------------------------------ */

static int btsink_scope_read(void *ctx, int32_t *dst, int max_frames,
                             int *rate, int *channels) {
    BtSinkUI *u = (BtSinkUI *)ctx;
    if (!u || !u->hooks.get_scope) return 0;
    return u->hooks.get_scope(u->hooks.ctx, dst, max_frames, rate, channels);
}

void btsink_build_streaming(BtSinkUI *u) {
    BtSinkStatus *st = &u->status;
    int y = 16;

    lv_obj_t *dev = ui_label_new(u->body,
        st->device[0] ? st->device : "蓝牙设备",
        u->fonts->text_lg, C_STRONG, 24, y);
    ui_label_dot(dev, 300, 34, LV_TEXT_ALIGN_LEFT);
    u->track_icon = ui_label_new(u->body, "", u->fonts->icon_xs, C_ACCENT,
                                 24, y + 38);
    u->track_label = ui_label_new(u->body, "A2DP 接收 · 音频来源",
                                  u->fonts->text_base, C_TEXT, 48, y + 36);
    ui_label_dot(u->track_label, 408, 24, LV_TEXT_ALIGN_LEFT);
    y += 74;

    u->badge_box = ui_obj_new(u->body, 376, 22, 80, 26);
    lv_obj_set_style_border_width(u->badge_box, 1, 0);
    lv_obj_set_style_border_color(u->badge_box, C_ACCENT, 0);
    lv_obj_set_style_border_opa(u->badge_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(u->badge_box, 3, 0);
    u->badge_label = ui_label_new(u->badge_box, "SBC", u->fonts->text_xs,
                                  C_ACCENT, 0, 0);
    lv_obj_center(u->badge_label);

    u->rate_label = ui_label_new(u->body, "—", u->fonts->text_xl, C_STRONG, 24, y);
    ui_label_dot(u->rate_label, 432, 52, LV_TEXT_ALIGN_LEFT);
    y += 62;

    u->codec_info = ui_label_new(u->body, "", u->fonts->text_base, C_TEXT, 24, y);
    ui_label_dot(u->codec_info, 432, 30, LV_TEXT_ALIGN_LEFT);
    y += 30;

    u->codec_sub = ui_label_new(u->body, "", u->fonts->text_xs, C_DIM, 24, y);
    ui_label_dot(u->codec_sub, 432, 22, LV_TEXT_ALIGN_LEFT);
    y += 30;

    btsink_add_line(u->body, y);
    y += 12;

    lv_obj_t *panel = sink_card(u->body, 24, y, 432, 190);
    lv_obj_set_style_radius(panel, 6, 0);
    u->scope = scope_view_create(panel, u->fonts, C_ACCENT, C_SCOPE_R);
    if (u->scope) {
        scope_view_set_source(u->scope, btsink_scope_read, u);
        scope_view_set_demo(u->scope, u->demo);
        scope_view_set_level(u->scope, st->level);
        scope_view_set_ms(u->scope, 20);
    }
    y += 202;

    btsink_add_line(u->body, y);
    y += 14;

    ui_label_new(u->body, "本次会话", u->fonts->text_sm, C_DIM, 24, y);
    y += 30;

    const char *labels[3] = { "已连接时长", "本次数据", "丢包 / 欠载" };
    for (int i = 0; i < 3; i++) {
        int x = 24 + i * 144;
        lv_obj_t *v = ui_label_new(u->body, "—", u->fonts->text_lg, C_STRONG, x, y);
        ui_label_dot(v, 132, 30, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *l = ui_label_new(u->body, labels[i], u->fonts->text_xs,
                                   C_DIM, x, y + 34);
        ui_label_dot(l, 132, 20, LV_TEXT_ALIGN_LEFT);
        if (i == 0) u->stat_time = v;
        else if (i == 1) u->stat_data = v;
        else u->stat_drops = v;
    }
    y += 70;

    btsink_add_line(u->body, y);
    y += 8;

    lv_obj_t *row = ui_obj_new(u->body, 0, y, UI_SCREEN_W, 72);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(row);
    ui_style_pressed(row, C_HOVER);
    lv_obj_add_event_cb(row, btsink_details_cb, LV_EVENT_CLICKED, u);
    lv_obj_t *rt = ui_label_new(row, "连接详情", u->fonts->text_base, C_TEXT, 24, 22);
    ui_label_dot(rt, 360, 28, LV_TEXT_ALIGN_LEFT);
    ui_label_new(row, LV_SYMBOL_RIGHT, u->fonts->icon_md, C_CHEVRON, 440, 24);

    btsink_update_stream_fields(u);
    if (u->scope) scope_view_tick(u->scope);
}

/* ------------------------------------------------------------------ */
/* details                                                             */
/* ------------------------------------------------------------------ */

static void detail_row(BtSinkUI *u, int y, const char *title, const char *value) {
    lv_obj_t *row = ui_obj_new(u->body, 0, y, UI_SCREEN_W, 80);
    lv_obj_t *t = ui_label_new(row, title, u->fonts->text_base, C_TEXT, 24, 24);
    ui_label_dot(t, 150, 30, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *v = ui_label_new(row, value, u->fonts->text_sm, C_MUTED, 180, 28);
    ui_label_dot(v, 276, 24, LV_TEXT_ALIGN_RIGHT);
    btsink_add_line(u->body, y + 79);
}

static void fmt_time(int ms, char *buf, size_t n) {
    if (ms < 0) ms = 0;
    int s = ms / 1000;
    snprintf(buf, n, "%d:%02d", s / 60, s % 60);
}

static const char *play_status_label(const char *status) {
    if (!status[0]) return "—";
    if (!strcmp(status, "playing")) return "播放中";
    if (!strcmp(status, "paused")) return "已暂停";
    if (!strcmp(status, "stopped")) return "已停止";
    if (!strcmp(status, "forward-seek")) return "快进";
    if (!strcmp(status, "reverse-seek")) return "快退";
    if (!strcmp(status, "error")) return "错误";
    return status;
}

void btsink_build_details(BtSinkUI *u) {
    BtSinkStatus *st = &u->status;
    char rate[32], buffered[48], drops[40], data[24];
    char play[80], pos[16], dur[16];
    btsink_fmt_rate(st->sample_rate, rate, sizeof(rate));
    snprintf(buffered, sizeof(buffered), "%d / %d ms",
             st->buffer_ms, st->delay_ms);
    snprintf(drops, sizeof(drops), "%d / %d", st->dropped, st->xrun);
    btsink_fmt_data(st->data_mb, data, sizeof(data));

    if (st->duration_ms > 0) {
        fmt_time(st->position_ms, pos, sizeof(pos));
        fmt_time(st->duration_ms, dur, sizeof(dur));
        snprintf(play, sizeof(play), "%s · %s / %s",
                 play_status_label(st->play_status), pos, dur);
    } else {
        snprintf(play, sizeof(play), "%s", play_status_label(st->play_status));
    }

    int y = 12;
    detail_row(u, y, "设备", st->device[0] ? st->device : "—"); y += 80;
    detail_row(u, y, "地址", st->address[0] ? st->address : "—"); y += 80;
    detail_row(u, y, "标题", st->title[0] ? st->title : "—"); y += 80;
    detail_row(u, y, "艺术家", st->artist[0] ? st->artist : "—"); y += 80;
    detail_row(u, y, "专辑", st->album[0] ? st->album : "—"); y += 80;
    detail_row(u, y, "播放", play); y += 80;
    detail_row(u, y, "编码", st->codec[0] ? st->codec : "SBC / AAC 待协商"); y += 80;
    detail_row(u, y, "采样率", rate); y += 80;
    detail_row(u, y, "声道", st->channels == 1 ? "单声道"
                            : st->channels >= 2 ? "立体声" : "—"); y += 80;
    detail_row(u, y, "缓冲 / 延迟", buffered); y += 80;
    detail_row(u, y, "丢包 / 欠载", drops); y += 80;
    detail_row(u, y, "本次数据", data); y += 80;
    detail_row(u, y, "输出", "本机耳机");
}

/* ------------------------------------------------------------------ */
/* callbacks                                                           */
/* ------------------------------------------------------------------ */

void btsink_activate_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    if (!u) return;
    if (!u->hooks.activate) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, "蓝牙接收不可用");
        return;
    }
    int rc = u->hooks.activate(u->hooks.ctx);
    if (rc >= 0) {
        btsink_set_status(u, BT_SINK_WAITING);
        btsink_build(u);
    } else if (u->hooks.on_toast) {
        u->hooks.on_toast(u->hooks.ctx, "无法启用蓝牙接收");
    }
}

void btsink_close_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    if (u) btsink_close_page(u);
}

void btsink_details_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    if (!u) return;
    u->view = SINK_VIEW_DETAILS;
    btsink_build(u);
}

void btsink_forget_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    lv_obj_t *btn = lv_event_get_current_target_obj(e);
    const char *addr = btn ? (const char *)lv_obj_get_user_data(btn) : NULL;
    if (!u || !addr || !addr[0]) return;
    if (!u->hooks.forget) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, "蓝牙后端不可用");
        return;
    }
    if (u->hooks.forget(u->hooks.ctx, addr) < 0) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, "忘记设备失败");
        return;
    }
    for (int i = 0; i < u->status.peer_count; i++) {
        if (!strcmp(u->status.peers[i].address, addr)) {
            for (int j = i; j + 1 < u->status.peer_count; j++)
                u->status.peers[j] = u->status.peers[j + 1];
            u->status.peer_count--;
            break;
        }
    }
    if (u->hooks.on_toast) u->hooks.on_toast(u->hooks.ctx, "已忘记该设备");
    btsink_build(u);
}
