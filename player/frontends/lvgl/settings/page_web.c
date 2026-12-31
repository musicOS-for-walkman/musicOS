/* settings/page_web.c - Web / REST / MCP sync service settings page (ADR-0103).
 *
 * Exposes:
 *   - 3-mode selector: Off / LAN (plain HTTP, trusted LAN only) / Tunnel (loopback)
 *   - Live URL, mDNS .local URL, running/quiescing/lease status & warnings
 *   - Sync Now row (page_web_sync.c)
 *   - Browser pairing flow: 8-digit code, countdown, URL, and native lv_qrcode
 *   - High-security toggle (device confirmation modal for Agent/manual tokens)
 *   - One-tap "Revoke All Sessions" with confirmation dialog
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "shared/log.h"

#include <stdio.h>
#include <string.h>

static lv_obj_t *web_card(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, C_ELEV, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 12, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, C_LINE, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void format_pair_code(const char *raw, char *out, size_t cap) {
    if (!raw || !raw[0]) {
        snprintf(out, cap, "----");
        return;
    }
    size_t n = strlen(raw);
    if (n == 8) {
        snprintf(out, cap, "%.4s - %.4s", raw, raw + 4);
    } else {
        snprintf(out, cap, "%s", raw);
    }
}

static void format_countdown(int rem_s, char *out, size_t cap) {
    if (rem_s < 0) rem_s = 0;
    snprintf(out, cap, TR(STR_WEB_REMAINING_FMT), rem_s / 60, rem_s % 60);
}

static int web_status_struct_equal(const SettingsWebStatus *a,
                                   const SettingsWebStatus *b) {
    if (!a || !b) return a == b;
    if (a->available != b->available || a->running != b->running ||
        a->high_security != b->high_security || a->port != b->port ||
        a->pair_active != b->pair_active ||
        a->lease_active != b->lease_active || a->quiescing != b->quiescing)
        return 0;
    if (strcmp(a->mode, b->mode) || strcmp(a->lan_ip, b->lan_ip) ||
        strcmp(a->hostname, b->hostname) || strcmp(a->url, b->url) ||
        strcmp(a->mdns_url, b->mdns_url) ||
        strcmp(a->pair_code, b->pair_code) ||
        strcmp(a->pair_url, b->pair_url) || strcmp(a->error, b->error))
        return 0;
    return web_sync_equal(a, b);
}

void web_close_modals(SettingsUI *s) {
    if (!s) return;
    if (s->web_modal) {
        lv_obj_delete(s->web_modal);
        s->web_modal = NULL;
    }
}

int web_modal_active(const SettingsUI *s) {
    return s && s->web_modal != NULL;
}

int web_handle_back(SettingsUI *s) {
    if (!s || !s->web_modal) return 0;
    web_close_modals(s);
    return 1;
}

/* ---- Callbacks -------------------------------------------------------- */

static void web_mode_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    const char *mode = (const char *)lv_obj_get_user_data(row);
    if (!s || !mode || !s->hooks.web_set_mode) return;
    if (!strcmp(s->web.mode, mode)) return;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 400.0);
    if (s->hooks.web_set_mode(s->hooks.ctx, mode) < 0) {
        show_toast(s, TR(STR_WEB_MODE_ERR));
        return;
    }
    snprintf(s->web.mode, sizeof(s->web.mode), "%s", mode);
    if (!strcmp(mode, "lan"))
        show_toast(s, TR(STR_WEB_TOAST_LAN));
    else if (!strcmp(mode, "tunnel"))
        show_toast(s, TR(STR_WEB_TOAST_TUNNEL));
    else
        show_toast(s, TR(STR_WEB_TOAST_OFF));
    settings_build_page(s);
}

static void web_high_sec_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.web.high_sec_sw || s->pg.web.updating) return;
    int on = lv_obj_has_state(s->pg.web.high_sec_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 400.0);
    if (!s->hooks.web_set_high_security ||
        s->hooks.web_set_high_security(s->hooks.ctx, on) < 0) {
        s->pg.web.updating = 1;
        lv_obj_set_state(s->pg.web.high_sec_sw, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.web.updating = 0;
        show_toast(s, TR(STR_WEB_HIGH_SEC_ERR));
        return;
    }
    s->web.high_security = on;
    show_toast(s, on ? TR(STR_WEB_HIGH_SEC_ON) : TR(STR_WEB_HIGH_SEC_OFF));
}

static void web_pair_start_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.web_pair_start) return;
    if (s->hooks.web_pair_start(s->hooks.ctx) < 0) {
        show_toast(s, TR(STR_WEB_ENABLE_FIRST));
        return;
    }
    show_toast(s, TR(STR_WEB_PAIR_OPENED));
}

static void web_pair_stop_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.web_pair_stop) return;
    (void)s->hooks.web_pair_stop(s->hooks.ctx);
    show_toast(s, TR(STR_WEB_PAIR_CLOSED));
}

static void web_revoke_cancel_cb(lv_event_t *e) {
    web_close_modals((SettingsUI *)lv_event_get_user_data(e));
}

static void web_revoke_confirm_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    web_close_modals(s);
    if (s->hooks.web_revoke_all && s->hooks.web_revoke_all(s->hooks.ctx) >= 0) {
        show_toast(s, TR(STR_WEB_REVOKED_ALL));
    } else {
        show_toast(s, TR(STR_WEB_REVOKE_ERR));
    }
}

static void web_revoke_open_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    web_close_modals(s);
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 400.0);

    UiDialog dlg;
    UiDialogParams p = {
        .title = TR(STR_WEB_REVOKE_TITLE),
        .cancel_text = TR(STR_CANCEL),
        .ok_text = TR(STR_WEB_REVOKE_CONFIRM),
        .ok_danger = 1,
        .cancel_cb = web_revoke_cancel_cb,
        .ok_cb = web_revoke_confirm_cb,
        .user = s,
    };
    ui_dialog_create(&dlg, s->overlay, s->fonts, &p);
    s->web_modal = dlg.shade;
    ui_dialog_show(&dlg, TR(STR_WEB_REVOKE_TITLE), TR(STR_WEB_REVOKE_BODY));
}

/* ---- Builder & Refresh ------------------------------------------------ */

static void add_mode_row(SettingsUI *s, int *y, const char *mode_id,
                         const char *title, const char *sub) {
    int active = !strcmp(s->web.mode, mode_id);
    SettingsRow r = add_row(s, *y, 88, NULL, title, sub,
                            active ? TR(STR_WEB_CURRENT) : "", 0, web_mode_cb, s);
    lv_obj_set_user_data(r.row, (void *)mode_id);
    if (active && r.value) lv_obj_set_style_text_color(r.value, C_ACCENT, 0);
    *y += 88;
}

void build_web(SettingsUI *s) {
    if (!s) return;
    const SettingsWebStatus *w = &s->web;
    s->web_rendered = *w;
    int y = 12;

    if (!w->available) {
        lv_obj_t *c = web_card(s->host, 24, y, UI_SCREEN_W - 48, 84);
        lv_obj_t *l = ui_label_new(c, TR(STR_WEB_WEBD_MISSING),
                                   s->fonts->text_sm, C_WARN, 18, 18);
        lv_obj_set_width(l, UI_SCREEN_W - 84);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        y += 98;
    }

    y = add_section(s, y, TR(STR_WEB_SEC_MODE));
    add_mode_row(s, &y, "off", TR(STR_WEB_MODE_OFF), TR(STR_WEB_MODE_OFF_SUB));
    add_mode_row(s, &y, "lan", TR(STR_WEB_MODE_LAN), TR(STR_WEB_MODE_LAN_SUB));
    add_mode_row(s, &y, "tunnel", TR(STR_WEB_MODE_TUNNEL), TR(STR_WEB_MODE_TUNNEL_SUB));

    if (strcmp(w->mode, "off") != 0) {
        y = add_section(s, y + 12, TR(STR_WEB_SEC_STATUS));
        int card_h = !strcmp(w->mode, "lan") ? 184 : 156;
        if (w->error[0]) card_h += 32;
        lv_obj_t *card = web_card(s->host, 24, y, UI_SCREEN_W - 48, card_h);
        int cy = 16;

        const char *st = w->quiescing ? TR(STR_WEB_ST_QUIESCING)
                       : w->running   ? (w->lease_active ? TR(STR_WEB_ST_RUNNING_LEASE)
                                                         : TR(STR_WEB_ST_RUNNING))
                       : (!strcmp(w->mode, "lan") && !s->wifi.connected)
                             ? TR(STR_WEB_ST_WAIT_WIFI) : TR(STR_WEB_ST_STOPPED);
        lv_color_t st_col = w->running && !w->quiescing ? C_ACCENT : C_WARN;
        ui_label_new(card, st, s->fonts->text_base, st_col, 18, cy);
        cy += 34;

        char line[192];
        if (!strcmp(w->mode, "lan")) {
            snprintf(line, sizeof(line), TR(STR_WEB_ADDR_FMT),
                     w->url[0] ? w->url : TR(STR_WEB_WAIT_LAN_IP));
            lv_obj_t *u1 = ui_label_new(card, line, s->fonts->text_sm, C_TEXT, 18, cy);
            ui_label_dot(u1, UI_SCREEN_W - 84, 26, LV_TEXT_ALIGN_LEFT);
            cy += 30;
            if (w->mdns_url[0]) {
                snprintf(line, sizeof(line), TR(STR_WEB_MDNS_FMT), w->mdns_url);
                lv_obj_t *u2 = ui_label_new(card, line, s->fonts->text_sm, C_MUTED, 18, cy);
                ui_label_dot(u2, UI_SCREEN_W - 84, 26, LV_TEXT_ALIGN_LEFT);
                cy += 30;
            }
            lv_obj_t *warn = ui_label_new(card, TR(STR_WEB_HTTP_WARN),
                s->fonts->text_sm, C_WARN, 18, cy);
            lv_obj_set_width(warn, UI_SCREEN_W - 84);
            lv_label_set_long_mode(warn, LV_LABEL_LONG_WRAP);
            cy += 42;
        } else {
            snprintf(line, sizeof(line), TR(STR_WEB_LOCAL_LISTEN_FMT),
                     w->port > 0 ? w->port : 8080);
            ui_label_new(card, line, s->fonts->text_sm, C_TEXT, 18, cy);
            cy += 30;
            snprintf(line, sizeof(line), "ssh -L %d:127.0.0.1:%d root@%s",
                     w->port > 0 ? w->port : 8080,
                     w->port > 0 ? w->port : 8080,
                     s->wifi.ip[0] ? s->wifi.ip : "<ip>");
            lv_obj_t *hint = ui_label_new(card, line, s->fonts->text_sm, C_MUTED, 18, cy);
            ui_label_dot(hint, UI_SCREEN_W - 84, 28, LV_TEXT_ALIGN_LEFT);
            cy += 36;
        }

        if (w->error[0]) {
            char err_buf[256];
            lv_obj_t *el = ui_label_new(card, i18n_localize(w->error, err_buf, sizeof(err_buf)),
                                        s->fonts->text_sm, C_WARN, 18, cy);
            ui_label_dot(el, UI_SCREEN_W - 84, 26, LV_TEXT_ALIGN_LEFT);
        }
        y += card_h + 14;

        y = add_section(s, y, TR(STR_WSYNC_SEC));
        y = web_sync_add_row(s, y) + 12;

        y = add_section(s, y, TR(STR_WEB_SEC_PAIR));
        if (w->pair_active && w->pair_code[0]) {
            lv_obj_t *pc = web_card(s->host, 24, y, UI_SCREEN_W - 48, 396);
            char code_fmt[32], cd[40];
            format_pair_code(w->pair_code, code_fmt, sizeof(code_fmt));
            format_countdown(w->pair_remaining_s, cd, sizeof(cd));

            lv_obj_t *cl = ui_label_new(pc, code_fmt, s->fonts->text_lg, C_STRONG, 0, 14);
            lv_obj_set_width(cl, UI_SCREEN_W - 48);
            lv_obj_set_style_text_align(cl, LV_TEXT_ALIGN_CENTER, 0);

            s->pg.web.pair_countdown = ui_label_new(pc, cd, s->fonts->text_sm,
                                                    C_ACCENT, 0, 50);
            lv_obj_set_width(s->pg.web.pair_countdown, UI_SCREEN_W - 48);
            lv_obj_set_style_text_align(s->pg.web.pair_countdown,
                                        LV_TEXT_ALIGN_CENTER, 0);

#if LV_USE_QRCODE
            const char *qr_payload = w->pair_url[0] ? w->pair_url : w->url;
            if (qr_payload && qr_payload[0]) {
                lv_obj_t *qbox = ui_obj_new(pc, (UI_SCREEN_W - 48 - 208) / 2,
                                            84, 208, 208);
                lv_obj_set_style_bg_color(qbox, lv_color_white(), 0);
                lv_obj_set_style_bg_opa(qbox, LV_OPA_COVER, 0);
                lv_obj_set_style_radius(qbox, 8, 0);

                lv_obj_t *qr = lv_qrcode_create(qbox);
                lv_qrcode_set_size(qr, ui_sz(192));
                lv_qrcode_set_dark_color(qr, lv_color_black());
                lv_qrcode_set_light_color(qr, lv_color_white());
                lv_qrcode_set_quiet_zone(qr, true);
                (void)lv_qrcode_update(qr, qr_payload, (uint32_t)strlen(qr_payload));
                lv_obj_center(qr);
            }
#endif
            if (w->pair_url[0]) {
                lv_obj_t *ul = ui_label_new(pc, w->pair_url, s->fonts->text_sm,
                                            C_DIM, 16, 300);
                ui_label_dot(ul, UI_SCREEN_W - 80, 26, LV_TEXT_ALIGN_CENTER);
            }
            ui_button(pc, 24, 334, UI_SCREEN_W - 96, 48, TR(STR_WEB_PAIR_STOP),
                      s->fonts->text_base, UI_BTN_OUTLINE, web_pair_stop_cb, s);
            y += 410;
        } else {
            ui_button(s->host, 24, y, UI_SCREEN_W - 48, 56,
                      w->running ? TR(STR_WEB_PAIR_START)
                                 : TR(STR_WEB_PAIR_DISABLED),
                      s->fonts->text_base,
                      w->running ? UI_BTN_ACCENT : UI_BTN_OUTLINE,
                      w->running ? web_pair_start_cb : NULL, s);
            y += 72;
        }
    }

    y = add_section(s, y + 8, TR(STR_WEB_SEC_SECURITY));
    SettingsRow hs = add_row(s, y, 92, NULL, TR(STR_WEB_HIGH_SEC),
                             w->high_security ? TR(STR_WEB_HIGH_SEC_SUB_ON)
                                              : TR(STR_WEB_HIGH_SEC_SUB_OFF),
                             NULL, 0, NULL, NULL);
    s->pg.web.high_sec_sw = settings_make_switch(s, &hs, w->high_security,
                                                 web_high_sec_cb);
    y += 108;

    ui_button(s->host, 24, y, UI_SCREEN_W - 48, 56, TR(STR_WEB_REVOKE_ALL_BTN),
              s->fonts->text_base, UI_BTN_DANGER, web_revoke_open_cb, s);
    y += 80;
    ui_obj_new(s->host, 0, y, 1, 24);
}

void refresh_web(SettingsUI *s) {
    if (!s || s->page != PAGE_WEB) return;
    if (!web_status_struct_equal(&s->web, &s->web_rendered)) {
        settings_build_page(s);
        return;
    }
    if (s->web.pair_active && s->pg.web.pair_countdown) {
        char cd[40];
        format_countdown(s->web.pair_remaining_s, cd, sizeof(cd));
        ui_label_set_if_changed(s->pg.web.pair_countdown, cd);
    }
    s->web_rendered.pair_remaining_s = s->web.pair_remaining_s;
}
