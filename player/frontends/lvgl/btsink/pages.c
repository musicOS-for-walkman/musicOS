#include "frontends/lvgl/btsink/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_cards.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_state.h"
#include "shared/i18n.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* idle / unavailable / fault                                          */
/* ------------------------------------------------------------------ */

static void state_page(BtSinkUI *u, const char *icon, int warn,
                       const char *title, const char *text, const char *note,
                       const char *action) {
    UiStateParams p = {
        .icon = icon, .warn = warn,
        .title = title, .text = text, .note = note,
        .action = action, .action_cb = btsink_activate_cb,
        .close = TR(STR_CLOSE), .close_cb = btsink_close_cb,
        .user = u,
    };
    ui_state_page(u->body, u->fonts, &p);
}

void btsink_build_idle(BtSinkUI *u) {
    state_page(u, LV_SYMBOL_BLUETOOTH, 0, TR(STR_BTSINK_IDLE_TITLE),
               TR(STR_BTSINK_IDLE_DESC), NULL, TR(STR_BTSINK_ENABLE_BTN));
}

void btsink_build_unavailable(BtSinkUI *u) {
    char loc[160];
    state_page(u, LV_SYMBOL_WARNING, 0, TR(STR_BTSINK_UNAVAILABLE),
               u->unavailable_reason[0]
                   ? i18n_localize(u->unavailable_reason, loc, sizeof(loc))
                   : TR(STR_BTSINK_UNSUPPORTED), NULL, NULL);
}

void btsink_build_error(BtSinkUI *u) {
    char loc[192];
    state_page(u, LV_SYMBOL_WARNING, 1, TR(STR_BTSINK_UNAVAILABLE),
               u->status.error[0]
                   ? i18n_localize(u->status.error, loc, sizeof(loc))
                   : TR(STR_BTSINK_SVC_NOT_READY), NULL, TR(STR_RETRY));
}

void btsink_build_disconnected(BtSinkUI *u) {
    char sub[160], dloc[128], eloc[192];
    snprintf(sub, sizeof(sub), TR(STR_BTSINK_PEER_DISC_FMT),
             u->status.device[0] ? i18n_localize(u->status.device, dloc, sizeof(dloc))
                                 : TR(STR_BTSINK_PEER_FALLBACK));
    state_page(u, LV_SYMBOL_BLUETOOTH, 0, TR(STR_BTSINK_DISCONNECTED), sub,
               u->status.error[0]
                   ? i18n_localize(u->status.error, eloc, sizeof(eloc)) : NULL,
               TR(STR_BTSINK_WAIT_AGAIN));
}

/* ------------------------------------------------------------------ */
/* waiting: embedded pairing/connection surface                       */
/* ------------------------------------------------------------------ */

void btsink_build_waiting(BtSinkUI *u) {
    BtSinkStatus *st = &u->status;
    int y = UI_GAP;

    char name[96];
    snprintf(name, sizeof(name), TR(STR_BTSINK_LOCAL_NAME_FMT),
             st->adapter_name[0] ? st->adapter_name : "musicOS");
    UiSummary c = ui_summary(u->body, y, u->fonts, LV_SYMBOL_BLUETOOTH,
                             TR(STR_BTSINK_WAITING_TITLE), name);
    y += c.h;
    y = ui_note(u->body, y, u->fonts,
                st->discoverable ? TR(STR_BTSINK_DISCOVERABLE)
                                 : TR(STR_BTSINK_NOT_DISCOVERABLE),
                st->discoverable ? C_ACCENT : C_WARN) - UI_MARGIN;
    y = ui_note(u->body, y - UI_GAP / 2, u->fonts, TR(STR_BTSINK_PAIR_HINT), C_MUTED);

    y = ui_section_label(u->body, y - UI_GAP, u->fonts, TR(STR_BTSINK_PAIRED_TITLE));
    if (st->peer_count == 0)
        y = ui_note(u->body, y, u->fonts, TR(STR_BTSINK_NO_PAIRED), C_MUTED);
    for (int i = 0; i < st->peer_count && i < BT_SINK_MAX_PEERS; i++) {
        BtSinkPeer *p = &st->peers[i];
        char ploc[128], sub[80];
        if (p->connected)
            snprintf(sub, sizeof(sub), "%s · %s", TR(STR_CONNECTED), p->address);
        else
            snprintf(sub, sizeof(sub), "%s", p->address);
        UiRowParams rp = {
            .title = p->name[0] ? i18n_localize(p->name, ploc, sizeof(ploc))
                                : TR(STR_BTSINK_BT_DEVICE),
            .sub = sub,
        };
        UiRow r = ui_row(u->body, y, u->fonts, &rp);
        if (p->connected) lv_obj_set_style_text_color(r.sub, C_ACCENT, 0);
        snprintf(u->peer_addr[i], sizeof(u->peer_addr[i]), "%s", p->address);
        lv_obj_t *forget = ui_row_button(&r, u->fonts, TR(STR_FORGET),
                                         btsink_forget_cb, u);
        lv_obj_set_user_data(forget, u->peer_addr[i]);
        y += r.h;
    }

    if (!st->transport_ready || !st->bluealsa_present || !st->endpoint_ready)
        ui_note(u->body, y, u->fonts, TR(STR_BTSINK_SVC_NOT_READY), C_WARN);
}

/* ------------------------------------------------------------------ */
/* connecting                                                          */
/* ------------------------------------------------------------------ */

void btsink_build_connecting(BtSinkUI *u) {
    const char *steps[3] = {
        TR(STR_BTSINK_STEP_CONNECT), TR(STR_BTSINK_STEP_CODEC),
        TR(STR_BTSINK_STEP_OUTPUT)
    };
    char dloc[128];
    ui_steps_page(u->body, u->fonts, TR(STR_BTSINK_CONNECTING_TITLE),
                  u->status.device[0]
                      ? i18n_localize(u->status.device, dloc, sizeof(dloc))
                      : TR(STR_BTSINK_REMOTE_BT_DEV),
                  steps, 3, 1);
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

    char dloc[128];
    lv_obj_t *dev = ui_label_new(u->body,
        st->device[0] ? i18n_localize(st->device, dloc, sizeof(dloc))
                      : TR(STR_BTSINK_BT_DEVICE),
        u->fonts->text_lg, C_STRONG, 24, y);
    ui_label_dot(dev, 300, 34, LV_TEXT_ALIGN_LEFT);
    u->track_icon = ui_label_new(u->body, "", u->fonts->icon_xs, C_ACCENT,
                                 24, y + 38);
    u->track_label = ui_label_new(u->body, TR(STR_BTSINK_A2DP_SOURCE),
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

    ui_line(u->body, UI_MARGIN, y, UI_SCREEN_W - 2 * UI_MARGIN);
    y += 12;

    lv_obj_t *panel = ui_card(u->body, UI_MARGIN, y,
                              UI_SCREEN_W - 2 * UI_MARGIN, 190);
    u->scope = scope_view_create(panel, u->fonts, C_ACCENT, C_SCOPE_R);
    if (u->scope) {
        scope_view_set_source(u->scope, btsink_scope_read, u);
        scope_view_set_demo(u->scope, u->demo);
        scope_view_set_level(u->scope, st->level);
        scope_view_set_ms(u->scope, 20);
    }
    y += 202;

    ui_line(u->body, UI_MARGIN, y, UI_SCREEN_W - 2 * UI_MARGIN);
    y += 14;

    ui_label_new(u->body, TR(STR_BTSINK_SESSION), u->fonts->text_sm, C_DIM, 24, y);
    y += 30;

    const UiStrId labels[3] = {
        STR_BTSINK_STAT_UPTIME, STR_BTSINK_STAT_DATA, STR_BTSINK_STAT_DROPS
    };
    for (int i = 0; i < 3; i++) {
        int x = 24 + i * 144;
        lv_obj_t *v = ui_label_new(u->body, "—", u->fonts->text_lg, C_STRONG, x, y);
        ui_label_dot(v, 132, 30, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *l = ui_label_new(u->body, TR(labels[i]), u->fonts->text_xs,
                                   C_DIM, x, y + 34);
        ui_label_dot(l, 132, 20, LV_TEXT_ALIGN_LEFT);
        if (i == 0) u->stat_time = v;
        else if (i == 1) u->stat_data = v;
        else u->stat_drops = v;
    }
    y += 70;

    ui_line(u->body, UI_MARGIN, y, UI_SCREEN_W - 2 * UI_MARGIN);
    UiRowParams details = {
        .title = TR(STR_BTSINK_DETAILS), .chevron = 1,
        .cb = btsink_details_cb, .user = u,
    };
    ui_row(u->body, y, u->fonts, &details);

    btsink_update_stream_fields(u);
    if (u->scope) scope_view_tick(u->scope);
}

/* ------------------------------------------------------------------ */
/* details                                                             */
/* ------------------------------------------------------------------ */

static int add_fact(BtSinkUI *u, int y, const char *name, const char *value) {
    return y + ui_fact_row(u->body, y, u->fonts, name, value, NULL, NULL).h;
}

static void fmt_time(int ms, char *buf, size_t n) {
    if (ms < 0) ms = 0;
    int s = ms / 1000;
    snprintf(buf, n, "%d:%02d", s / 60, s % 60);
}

static const char *play_status_label(const char *status) {
    if (!status[0]) return "—";
    if (!strcmp(status, "playing")) return TR(STR_BTSINK_PLAY_PLAYING);
    if (!strcmp(status, "paused")) return TR(STR_BTSINK_PLAY_PAUSED);
    if (!strcmp(status, "stopped")) return TR(STR_BTSINK_PLAY_STOPPED);
    if (!strcmp(status, "forward-seek")) return TR(STR_BTSINK_PLAY_FWD);
    if (!strcmp(status, "reverse-seek")) return TR(STR_BTSINK_PLAY_REV);
    if (!strcmp(status, "error")) return TR(STR_BTSINK_PLAY_ERR);
    return status;
}

void btsink_build_details(BtSinkUI *u) {
    BtSinkStatus *st = &u->status;
    char rate[32], buffered[48], drops[40], data[24], dloc[128];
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

    int y = 0;
    y = add_fact(u, y, TR(STR_BTSINK_DET_DEVICE),
               st->device[0] ? i18n_localize(st->device, dloc, sizeof(dloc)) : "—");
    y = add_fact(u, y, TR(STR_BTSINK_DET_ADDR), st->address[0] ? st->address : "—");
    y = add_fact(u, y, TR(STR_BTSINK_DET_TITLE), st->title[0] ? st->title : "—");
    y = add_fact(u, y, TR(STR_BTSINK_DET_ARTIST), st->artist[0] ? st->artist : "—");
    y = add_fact(u, y, TR(STR_BTSINK_DET_ALBUM), st->album[0] ? st->album : "—");
    y = add_fact(u, y, TR(STR_BTSINK_DET_PLAYBACK), play);
    y = add_fact(u, y, TR(STR_BTSINK_DET_CODEC),
               st->codec[0] ? st->codec : TR(STR_BTSINK_CODEC_PENDING));
    y = add_fact(u, y, TR(STR_BTSINK_DET_RATE), rate);
    y = add_fact(u, y, TR(STR_BTSINK_DET_CHANNELS),
               st->channels == 1 ? TR(STR_UAC_MONO)
               : st->channels >= 2 ? TR(STR_UAC_STEREO) : "—");
    y = add_fact(u, y, TR(STR_BTSINK_DET_LATENCY), buffered);
    y = add_fact(u, y, TR(STR_BTSINK_STAT_DROPS), drops);
    y = add_fact(u, y, TR(STR_BTSINK_STAT_DATA), data);
    y = add_fact(u, y, TR(STR_BTSINK_DET_OUTPUT), TR(STR_BTSINK_LOCAL_HP));
}

/* ------------------------------------------------------------------ */
/* callbacks                                                           */
/* ------------------------------------------------------------------ */

void btsink_activate_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    if (!u) return;
    if (!u->hooks.activate) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, TR(STR_BTSINK_UNAVAILABLE));
        return;
    }
    int rc = u->hooks.activate(u->hooks.ctx);
    if (rc >= 0) {
        btsink_set_status(u, BT_SINK_WAITING);
        btsink_build(u);
    } else if (u->hooks.on_toast) {
        u->hooks.on_toast(u->hooks.ctx, TR(STR_BTSINK_ENABLE_FAILED));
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
            u->hooks.on_toast(u->hooks.ctx, TR(STR_BTSINK_BACKEND_UNAVAILABLE));
        return;
    }
    if (u->hooks.forget(u->hooks.ctx, addr) < 0) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, TR(STR_BTSINK_FORGET_FAILED));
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
    if (u->hooks.on_toast) u->hooks.on_toast(u->hooks.ctx, TR(STR_BTSINK_FORGOTTEN));
    btsink_build(u);
}
