#include "frontends/lvgl/btsink/internal.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/app/display_lvgl.h"

#include <string.h>

static void btsink_scope_timer_cb(lv_timer_t *t);

void btsink_label_wrap(lv_obj_t *l, int w, int h, lv_text_align_t align) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(l, w, h);
    lv_obj_set_style_text_align(l, align, 0);
    lv_obj_set_style_text_line_space(l, 6, 0);
}

void btsink_add_line(lv_obj_t *parent, int y) {
    lv_obj_t *line = ui_obj_new(parent, 24, y, 432, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
}

void btsink_set_status(BtSinkUI *u, BtSinkState state) {
    if (!u) return;
    u->status.state = state;
    u->state = state;
}

/* ------------------------------------------------------------------ */
/* formatting                                                          */
/* ------------------------------------------------------------------ */

void btsink_fmt_rate(int rate, char *buf, size_t n) {
    if (rate <= 0) {
        snprintf(buf, n, "—");
        return;
    }
    if (rate % 1000 == 0) snprintf(buf, n, "%d.0 kHz", rate / 1000);
    else snprintf(buf, n, "%.1f kHz", (double)rate / 1000.0);
}

void btsink_fmt_uptime(int seconds, char *buf, size_t n) {
    if (seconds < 0) seconds = 0;
    int h = seconds / 3600;
    int m = (seconds % 3600) / 60;
    int s = seconds % 60;
    snprintf(buf, n, "%02d:%02d:%02d", h, m, s);
}

void btsink_fmt_data(int mb, char *buf, size_t n) {
    if (mb < 1000) snprintf(buf, n, "%d MB", mb);
    else snprintf(buf, n, "%.1f GB", (double)mb / 1000.0);
}

void btsink_ui_status_line(const BtSinkUI *u, char *buf, size_t size) {
    if (!u || !u->visible || size == 0) {
        if (size) buf[0] = 0;
        return;
    }
    if (u->unavailable) {
        snprintf(buf, size, "%s", TR(STR_BTSINK_STATUS_UNAVAIL));
        return;
    }
    switch (u->state) {
    case BT_SINK_STREAMING: {
        char rate[24];
        btsink_fmt_rate(u->status.sample_rate, rate, sizeof(rate));
        snprintf(buf, size, TR(STR_BTSINK_STATUS_STREAM_FMT),
                 u->status.codec[0] ? u->status.codec : "SBC", rate);
        break;
    }
    case BT_SINK_CONNECTING:
        snprintf(buf, size, "%s", TR(STR_BTSINK_STATUS_CONNECTING));
        break;
    case BT_SINK_WAITING:
        snprintf(buf, size, "%s", TR(STR_BTSINK_STATUS_WAITING));
        break;
    case BT_SINK_DISCONNECTED:
        snprintf(buf, size, "%s", TR(STR_BTSINK_STATUS_DISC));
        break;
    case BT_SINK_ERROR:
        snprintf(buf, size, "%s", TR(STR_BTSINK_STATUS_ERR));
        break;
    default:
        snprintf(buf, size, "%s", TR(STR_BTSINK_TITLE));
        break;
    }
}

/* ------------------------------------------------------------------ */
/* build / refresh                                                     */
/* ------------------------------------------------------------------ */

void btsink_update_header(BtSinkUI *u) {
    lv_label_set_text(u->title, TR(STR_BTSINK_TITLE));
    ui_set_hidden(u->subtitle, 1);
    if (u->view == SINK_VIEW_DETAILS)
        lv_label_set_text(u->title, TR(STR_BTSINK_DETAILS));
}

void btsink_clear_dynamic(BtSinkUI *u) {
    scope_view_free(u->scope);
    u->scope = NULL;
    u->badge_box = NULL;
    u->badge_label = NULL;
    u->rate_label = NULL;
    u->codec_info = NULL;
    u->codec_sub = NULL;
    u->stat_time = NULL;
    u->stat_data = NULL;
    u->stat_drops = NULL;
    u->track_label = NULL;
    u->track_icon = NULL;
}

/* Cheap change detector for the waiting page: paired peers, names, connected
 * flags and discoverability.  Without it a phone that pairs while the page is
 * open would not show up until some other state changed. */
static uint32_t peer_signature(const BtSinkStatus *st) {
    uint32_t h = 2166136261u;
    const unsigned char *p = (const unsigned char *)st->adapter_name;
    while (*p) { h = (h ^ *p++) * 16777619u; }
    h = (h ^ (uint32_t)st->discoverable) * 16777619u;
    h = (h ^ (uint32_t)st->endpoint_ready) * 16777619u;
    h = (h ^ (uint32_t)st->bluealsa_present) * 16777619u;
    h = (h ^ (uint32_t)st->peer_count) * 16777619u;
    for (int i = 0; i < st->peer_count && i < BT_SINK_MAX_PEERS; i++) {
        const unsigned char *a = (const unsigned char *)st->peers[i].address;
        while (*a) { h = (h ^ *a++) * 16777619u; }
        const unsigned char *n = (const unsigned char *)st->peers[i].name;
        while (*n) { h = (h ^ *n++) * 16777619u; }
        h = (h ^ (uint32_t)st->peers[i].connected) * 16777619u;
    }
    return h;
}

void btsink_build(BtSinkUI *u) {
    if (!u) return;
    btsink_clear_dynamic(u);
    btsink_update_header(u);
    lv_obj_clean(u->body);
    lv_obj_scroll_to_y(u->body, 0, LV_ANIM_OFF);

    if (u->unavailable) {
        btsink_build_unavailable(u);
        return;
    }
    if (u->view == SINK_VIEW_DETAILS) {
        btsink_build_details(u);
        return;
    }

    switch (u->state) {
    case BT_SINK_IDLE:
        btsink_build_idle(u);
        break;
    case BT_SINK_WAITING:
        btsink_build_waiting(u);
        break;
    case BT_SINK_CONNECTING:
        btsink_build_connecting(u);
        break;
    case BT_SINK_STREAMING:
        btsink_build_streaming(u);
        break;
    case BT_SINK_DISCONNECTED:
        btsink_build_disconnected(u);
        break;
    case BT_SINK_ERROR:
    default:
        btsink_build_error(u);
        break;
    }
}

void btsink_update_stream_fields(BtSinkUI *u) {
    BtSinkStatus *st = &u->status;
    char buf[96], rate[24];

    if (u->track_label) {
        char line[200];
        const char *sym = "";
        if (!strcmp(st->play_status, "playing")) sym = LV_SYMBOL_PLAY;
        else if (!strcmp(st->play_status, "paused")) sym = LV_SYMBOL_PAUSE;
        else if (!strcmp(st->play_status, "stopped")) sym = LV_SYMBOL_STOP;
        int has_meta = st->title[0] || st->artist[0];
        if (u->track_icon)
            ui_label_set_if_changed(u->track_icon, has_meta ? sym : "");

        if (st->title[0] && st->artist[0])
            snprintf(line, sizeof(line), "%s — %s", st->title, st->artist);
        else if (st->title[0])
            snprintf(line, sizeof(line), "%s", st->title);
        else if (st->artist[0])
            snprintf(line, sizeof(line), "%s", st->artist);
        else
            snprintf(line, sizeof(line), "%s", TR(STR_BTSINK_A2DP_SOURCE));
        ui_label_set_if_changed(u->track_label, line);
    }

    btsink_fmt_rate(st->sample_rate, rate, sizeof(rate));
    if (u->rate_label) lv_label_set_text(u->rate_label, rate);

    if (u->badge_label) {
        if (st->codec[0]) lv_label_set_text(u->badge_label, st->codec);
        else lv_label_set_text(u->badge_label, "—");
        lv_obj_set_style_border_color(u->badge_box,
            st->codec[0] ? C_ACCENT : C_LINE, 0);
        lv_obj_set_style_text_color(u->badge_label,
            st->codec[0] ? C_ACCENT : C_DIM, 0);
    }

    if (u->codec_info) {
        const char *ch = st->channels == 1 ? TR(STR_UAC_MONO)
                       : st->channels >= 2 ? TR(STR_UAC_STEREO) : "";
        if (st->codec[0] && ch[0])
            snprintf(buf, sizeof(buf), "%s · %s", st->codec, ch);
        else if (st->codec[0])
            snprintf(buf, sizeof(buf), "%s", st->codec);
        else
            snprintf(buf, sizeof(buf), "%s", TR(STR_BTSINK_WAIT_CODEC));
        lv_label_set_text(u->codec_info, buf);
    }

    if (u->codec_sub && !st->playing) {
        lv_label_set_text(u->codec_sub, TR(STR_BTSINK_WAIT_PLAY));
    } else if (u->codec_sub) {
        if (st->buffer_ms > 0 && st->delay_ms > 0)
            snprintf(buf, sizeof(buf), TR(STR_BTSINK_BUF_DELAY_FMT),
                     st->buffer_ms, st->delay_ms);
        else if (st->buffer_ms > 0)
            snprintf(buf, sizeof(buf), TR(STR_BTSINK_BUF_FMT), st->buffer_ms);
        else
            snprintf(buf, sizeof(buf), "%s", TR(STR_BTSINK_BUF_PENDING));
        lv_label_set_text(u->codec_sub, buf);
    }

    char uptime[16], data[24];
    btsink_fmt_uptime(st->uptime_s, uptime, sizeof(uptime));
    btsink_fmt_data(st->data_mb, data, sizeof(data));
    if (u->stat_time) lv_label_set_text(u->stat_time, uptime);
    if (u->stat_data) lv_label_set_text(u->stat_data, data);
    if (u->stat_drops) {
        snprintf(buf, sizeof(buf), "%d / %d", st->dropped, st->xrun);
        lv_label_set_text(u->stat_drops, buf);
    }
}

/* ------------------------------------------------------------------ */
/* demo states (--dump only)                                           */
/* ------------------------------------------------------------------ */

static void btsink_demo_peers(BtSinkStatus *st) {
    st->peer_count = 2;
    snprintf(st->peers[0].name, sizeof(st->peers[0].name), "iPhone 15");
    snprintf(st->peers[0].address, sizeof(st->peers[0].address), "AC:12:2F:00:11:01");
    snprintf(st->peers[1].name, sizeof(st->peers[1].name), "MacBook Pro");
    snprintf(st->peers[1].address, sizeof(st->peers[1].address), "B0:A3:F2:FC:3D:97");
}

static void btsink_demo_stream(BtSinkStatus *st) {
    memset(st, 0, sizeof(*st));
    st->state = BT_SINK_STREAMING;
    snprintf(st->device, sizeof(st->device), "iPhone 15");
    snprintf(st->address, sizeof(st->address), "AC:12:2F:00:11:01");
    snprintf(st->codec, sizeof(st->codec), "SBC");
    snprintf(st->adapter_name, sizeof(st->adapter_name), "musicOS");
    st->discoverable = 1;
    st->transport_ready = 1;
    st->endpoint_ready = 1;
    st->bluealsa_present = 1;
    st->sample_rate = 44100;
    st->channels = 2;
    st->buffer_ms = 160;
    st->delay_ms = 190;
    st->dropped = 0;
    st->xrun = 1;
    st->uptime_s = 254;
    st->data_mb = 37;
    st->level = 58;
    st->playing = 1;
    snprintf(st->title, sizeof(st->title), "%s", TR(STR_BTSINK_DEMO_TITLE));
    snprintf(st->artist, sizeof(st->artist), "%s", TR(STR_BTSINK_DEMO_ARTIST));
    snprintf(st->album, sizeof(st->album), "%s", TR(STR_BTSINK_DEMO_ALBUM));
    snprintf(st->play_status, sizeof(st->play_status), "playing");
    st->position_ms = 83000;
    st->duration_ms = 227000;
}

int btsink_ui_is_demo(const BtSinkUI *u) {
    return u && u->demo;
}

void btsink_ui_set_demo(BtSinkUI *u, const char *which) {
    if (!u) return;
    if (!which || !*which) which = "waiting";
    u->demo = 1;
    u->demo_view = SINK_VIEW_MAIN;
    memset(&u->demo_status, 0, sizeof(u->demo_status));

    if (!strcmp(which, "idle") || !strcmp(which, "off")) {
        u->demo_status.state = BT_SINK_IDLE;
        snprintf(u->demo_status.adapter_name, sizeof(u->demo_status.adapter_name),
                 "musicOS");
    } else if (!strcmp(which, "connecting")) {
        u->demo_status.state = BT_SINK_CONNECTING;
        snprintf(u->demo_status.device, sizeof(u->demo_status.device), "iPhone 15");
        snprintf(u->demo_status.address, sizeof(u->demo_status.address),
                 "AC:12:2F:00:11:01");
        snprintf(u->demo_status.adapter_name, sizeof(u->demo_status.adapter_name),
                 "musicOS");
        u->demo_status.discoverable = 1;
        btsink_demo_peers(&u->demo_status);
    } else if (!strcmp(which, "streaming") || !strcmp(which, "stream")) {
        btsink_demo_stream(&u->demo_status);
    } else if (!strcmp(which, "details")) {
        btsink_demo_stream(&u->demo_status);
        u->demo_view = SINK_VIEW_DETAILS;
    } else if (!strcmp(which, "exit") || !strcmp(which, "confirm")) {
        btsink_demo_stream(&u->demo_status);
        u->demo_view = SINK_VIEW_DIALOG;
    } else if (!strcmp(which, "disconnected") || !strcmp(which, "disconnect")) {
        u->demo_status.state = BT_SINK_DISCONNECTED;
        snprintf(u->demo_status.device, sizeof(u->demo_status.device), "iPhone 15");
        snprintf(u->demo_status.address, sizeof(u->demo_status.address),
                 "AC:12:2F:00:11:01");
        snprintf(u->demo_status.adapter_name, sizeof(u->demo_status.adapter_name),
                 "musicOS");
        u->demo_status.discoverable = 1;
        snprintf(u->demo_status.error, sizeof(u->demo_status.error),
                 "%s", TR(STR_BTSINK_DEMO_DISC));
    } else if (!strcmp(which, "error")) {
        u->demo_status.state = BT_SINK_ERROR;
        snprintf(u->demo_status.error, sizeof(u->demo_status.error),
                 "%s", TR(STR_BTSINK_DEMO_ERR));
        snprintf(u->demo_status.adapter_name, sizeof(u->demo_status.adapter_name),
                 "musicOS");
    } else { /* waiting */
        u->demo_status.state = BT_SINK_WAITING;
        snprintf(u->demo_status.adapter_name, sizeof(u->demo_status.adapter_name),
                 "musicOS");
        u->demo_status.discoverable = 1;
        u->demo_status.transport_ready = 1;
        u->demo_status.endpoint_ready = 1;
        u->demo_status.bluealsa_present = 1;
        btsink_demo_peers(&u->demo_status);
    }

    u->state = u->demo_status.state;
    u->status = u->demo_status;
    u->view = u->demo_view;
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

BtSinkUI *btsink_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                           const BtSinkHooks *hooks) {
    if (!parent) return NULL;
    BtSinkUI *u = calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->fonts = fonts;
    if (hooks) u->hooks = *hooks;

    btsink_make_shell(u, parent);
    u->scope_timer = lv_timer_create(btsink_scope_timer_cb, 33, u);
    u->view = SINK_VIEW_MAIN;
    u->state = BT_SINK_IDLE;
    u->status.state = BT_SINK_IDLE;
    return u;
}

void btsink_ui_set_unavailable(BtSinkUI *u, const char *reason) {
    if (!u) return;
    u->unavailable = 1;
    if (reason && reason[0])
        snprintf(u->unavailable_reason, sizeof(u->unavailable_reason), "%s", reason);
    if (u->visible) btsink_build(u);
}

void btsink_ui_open(BtSinkUI *u) {
    if (!u) return;
    u->visible = 1;
    ui_set_hidden(u->overlay, 0);
    lv_obj_move_foreground(u->overlay);

    if (u->demo) {
        u->status = u->demo_status;
        u->state = u->status.state;
        u->view = u->demo_view;
    } else {
        u->view = SINK_VIEW_MAIN;
        if (u->hooks.get_status) u->hooks.get_status(u->hooks.ctx, &u->status);
        u->state = u->status.state;
    }

    u->peer_sig = peer_signature(&u->status);
    btsink_build(u);
    ui_dialog_hide(&u->dialog);
    if (u->view == SINK_VIEW_DIALOG) btsink_ask_exit(u);
    ui_transition_slide_in(u->overlay);
    LOG_I("btsink", "open state=%d view=%d demo=%d\n",
            (int)u->state, (int)u->view, u->demo);
}

void btsink_ui_close(BtSinkUI *u) {
    if (!u || !u->visible) return;
    u->visible = 0;
    u->view = SINK_VIEW_MAIN;
    ui_dialog_hide(&u->dialog);
    ui_set_hidden(u->overlay, 1);
    LOG_I("btsink", "close\n");
    if (u->hooks.on_close) u->hooks.on_close(u->hooks.ctx);
}

int btsink_ui_is_open(const BtSinkUI *u) {
    return u && u->visible;
}

void btsink_ui_tick(BtSinkUI *u) {
    if (!u || !u->visible) return;
    BtSinkState before = u->state;

    if (u->demo) {
        u->status = u->demo_status;
        u->status.state = u->state;
    } else if (u->hooks.get_status) {
        u->hooks.get_status(u->hooks.ctx, &u->status);
        u->state = u->status.state;
    }

    uint32_t sig = peer_signature(&u->status);
    if (u->state != before ||
        (u->view == SINK_VIEW_MAIN && u->state == BT_SINK_WAITING &&
         sig != u->peer_sig)) {
        u->peer_sig = sig;
        btsink_build(u);
        return;
    }
    u->peer_sig = sig;
    if (u->scope) scope_view_set_level(u->scope, u->status.level);
    if (u->view == SINK_VIEW_MAIN && u->rate_label)
        btsink_update_stream_fields(u);
}

void btsink_ui_destroy(BtSinkUI *u) {
    if (!u) return;
    if (u->scope_timer) {
        lv_timer_delete(u->scope_timer);
        u->scope_timer = NULL;
    }
    scope_view_free(u->scope);
    u->scope = NULL;
    if (u->overlay) lv_obj_delete(u->overlay);
    free(u);
}

static void btsink_close_now(void *ctx) {
    btsink_ui_close((BtSinkUI *)ctx);
}

void btsink_close_page(BtSinkUI *u) {
    if (!u || !u->visible) return;
    if (!ui_transition_close(u->overlay, btsink_close_now, u))
        btsink_ui_close(u);
}

static void btsink_scope_timer_cb(lv_timer_t *t) {
    BtSinkUI *u = (BtSinkUI *)lv_timer_get_user_data(t);
    if (!u || !u->visible || u->state != BT_SINK_STREAMING || !u->scope) return;
    /* Panel off: the bridge/player already consumed the PCM; recomputing the
     * scope at 30 Hz only burns CPU and wakes the SoC. */
    if (display_is_paused()) return;
    scope_view_tick(u->scope);
}
