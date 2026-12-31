/* settings/page_web_sync.c - Settings > Web & Sync > Sync Now (RFC-0008).
 *
 * Lists the sync apps that have waited for a request from this device, and
 * asks the picked one to start.  An app that is away can be picked too: the
 * request waits a minute, so it can be opened on the computer afterwards.
 * What gets synced, and whether anything is removed, is up to the app.
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define ROW_H 88

static int request_active(const SettingsSyncRequest *r) {
    return r->state[0] && strcmp(r->state, "done") != 0 &&
           strcmp(r->state, "failed") != 0;
}

/* Everything but the progress, which only changes a label. */
static int request_same(const SettingsSyncRequest *a,
                        const SettingsSyncRequest *b) {
    return !strcmp(a->host_id, b->host_id) && !strcmp(a->name, b->name) &&
           !strcmp(a->state, b->state) && !strcmp(a->reason, b->reason) &&
           !strcmp(a->message, b->message);
}

int web_sync_equal(const SettingsWebStatus *a, const SettingsWebStatus *b) {
    if (a->sync_host_count != b->sync_host_count ||
        !request_same(&a->sync_request, &b->sync_request))
        return 0;
    for (int i = 0; i < a->sync_host_count; i++) {
        const SettingsSyncHost *x = &a->sync_hosts[i], *y = &b->sync_hosts[i];
        if (strcmp(x->id, y->id) || strcmp(x->name, y->name) ||
            x->ready != y->ready || x->expired != y->expired ||
            x->last_seen != y->last_seen)
            return 0;
    }
    return 1;
}

static const char *failure_text(const char *reason) {
    if (!strcmp(reason, "no_answer")) return TR(STR_WSYNC_FAIL_NO_ANSWER);
    if (!strcmp(reason, "lost"))      return TR(STR_WSYNC_FAIL_LOST);
    if (!strcmp(reason, "storage"))   return TR(STR_WSYNC_FAIL_STORAGE);
    if (!strcmp(reason, "revoked"))   return TR(STR_WSYNC_FAIL_REVOKED);
    return TR(STR_WSYNC_FAIL_APP);
}

static const char *state_title(const SettingsSyncRequest *r) {
    if (!strcmp(r->state, "waiting")) return TR(STR_WSYNC_ST_WAITING);
    if (!strcmp(r->state, "syncing")) return TR(STR_WSYNC_ST_SYNCING);
    if (!strcmp(r->state, "confirm")) return TR(STR_WSYNC_ST_CONFIRM);
    if (!strcmp(r->state, "done"))    return TR(STR_WSYNC_ST_DONE);
    if (!strcmp(r->reason, "cancelled")) return TR(STR_WSYNC_ST_CANCELLED);
    return TR(STR_WSYNC_ST_FAILED);
}

static void state_detail(const SettingsSyncRequest *r, char *out, size_t cap) {
    out[0] = 0;
    if (!strcmp(r->state, "syncing") && r->total > 0)
        snprintf(out, cap, TR(STR_WSYNC_PROGRESS_FMT), r->done, r->total);
    else if (r->message[0])
        snprintf(out, cap, "%s", r->message);
    else if (!strcmp(r->state, "waiting"))
        snprintf(out, cap, "%s", TR(STR_WSYNC_HINT_WAITING));
    else if (!strcmp(r->state, "confirm"))
        snprintf(out, cap, "%s", TR(STR_WSYNC_HINT_CONFIRM));
    else if (!strcmp(r->state, "failed") && strcmp(r->reason, "cancelled") != 0)
        snprintf(out, cap, "%s", failure_text(r->reason));
}

static void host_detail(const SettingsSyncHost *h, int busy, char *out,
                        size_t cap) {
    long long ago = (long long)time(NULL) - h->last_seen;
    if (h->expired)
        snprintf(out, cap, "%s", TR(STR_WSYNC_EXPIRED));
    else if (h->ready)
        snprintf(out, cap, "%s", TR(busy ? STR_WSYNC_CONNECTED : STR_WSYNC_READY));
    else if (h->last_seen <= 0 || ago < 0)      /* the clock was set back */
        snprintf(out, cap, "%s", TR(STR_WSYNC_AWAY));
    else if (ago < 3600)
        snprintf(out, cap, TR(STR_WSYNC_AWAY_MIN_FMT), (int)(ago / 60) + 1);
    else if (ago < 86400)
        snprintf(out, cap, TR(STR_WSYNC_AWAY_HOUR_FMT), (int)(ago / 3600));
    else
        snprintf(out, cap, TR(STR_WSYNC_AWAY_DAY_FMT), (int)(ago / 86400));
}

static void host_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(row);
    if (!s || i < 0 || i >= s->web_rendered.sync_host_count) return;
    /* The list the user sees, not one that came in since. */
    const SettingsSyncHost *h = &s->web_rendered.sync_hosts[i];
    if (h->expired) {
        show_toast(s, TR(STR_WSYNC_TOAST_EXPIRED));
        return;
    }
    if (request_active(&s->web.sync_request)) {
        show_toast(s, TR(STR_WSYNC_TOAST_BUSY));
        return;
    }
    if (!s->hooks.web_sync || s->hooks.web_sync(s->hooks.ctx, h->id) < 0)
        show_toast(s, TR(STR_WSYNC_TOAST_ERR));
}

static void cancel_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.web_sync) return;
    if (s->hooks.web_sync(s->hooks.ctx, NULL) < 0)
        show_toast(s, TR(STR_WSYNC_TOAST_ERR));
}

static lv_obj_t *wrapped(lv_obj_t *parent, const char *text, SettingsUI *s,
                         lv_color_t col, int x, int y, int w) {
    lv_obj_t *l = ui_label_new(parent, text, s->fonts->text_sm, col, x, y);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* Two lines of detail fit; the app's text is at most 95 bytes. */
static int add_request_card(SettingsUI *s, int y) {
    const SettingsSyncRequest *r = &s->web.sync_request;
    int active = request_active(r);
    int bad = !strcmp(r->state, "failed") || !strcmp(r->state, "confirm");
    char detail[160];
    state_detail(r, detail, sizeof(detail));
    int h = active ? 212 : detail[0] ? 146 : 88;
    lv_obj_t *c = ui_obj_new(s->host, 24, y, UI_SCREEN_W - 48, h);
    lv_obj_set_style_bg_color(c, C_ELEV, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, C_LINE, 0);
    lv_obj_set_style_border_opa(c, LV_OPA_COVER, 0);

    ui_label_new(c, state_title(r), s->fonts->text_base, bad ? C_WARN : C_ACCENT,
                 18, 14);
    lv_obj_t *who = ui_label_new(c, r->name, s->fonts->text_sm, C_TEXT, 18, 48);
    ui_label_dot(who, UI_SCREEN_W - 84, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.web_sync.detail = wrapped(c, detail, s, C_MUTED, 18, 80,
                                    UI_SCREEN_W - 84);
    if (active)
        ui_button(c, 18, 148, UI_SCREEN_W - 84, 48, TR(STR_CANCEL),
                  s->fonts->text_base, UI_BTN_OUTLINE, cancel_cb, s);
    return y + h + 14;
}

int web_sync_add_row(SettingsUI *s, int y) {
    const SettingsWebStatus *w = &s->web;
    int ready = 0;
    for (int i = 0; i < w->sync_host_count; i++) ready += w->sync_hosts[i].ready;
    char value[48] = "";
    if (request_active(&w->sync_request))
        snprintf(value, sizeof(value), "%s", TR(STR_WSYNC_VALUE_ACTIVE));
    else if (ready > 0)
        snprintf(value, sizeof(value), TR(STR_WSYNC_VALUE_READY_FMT), ready);
    SettingsRow r = add_row(s, y, ROW_H, LV_SYMBOL_REFRESH,
                            TR(STR_SET_PAGE_WEB_SYNC), TR(STR_WSYNC_ROW_SUB),
                            value, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_WEB_SYNC);
    if (r.value) lv_obj_set_style_text_color(r.value, C_ACCENT, 0);
    return y + ROW_H;
}

void build_web_sync(SettingsUI *s) {
    if (!s) return;
    const SettingsWebStatus *w = &s->web;
    s->web_rendered = *w;
    int y = 12;

    if (w->sync_request.state[0]) y = add_request_card(s, y);

    y = add_section(s, y, TR(STR_WSYNC_SEC_APPS));
    if (!w->running) {
        wrapped(s->host, TR(STR_WSYNC_OFF), s, C_WARN, 24, y + 8, UI_SCREEN_W - 48);
        return;
    }
    if (w->sync_host_count == 0) {
        wrapped(s->host, TR(STR_WSYNC_EMPTY), s, C_MUTED, 24, y + 8,
                UI_SCREEN_W - 48);
        return;
    }
    for (int i = 0; i < w->sync_host_count; i++) {
        const SettingsSyncHost *h = &w->sync_hosts[i];
        char sub[128];
        host_detail(h, request_active(&w->sync_request), sub, sizeof(sub));
        SettingsRow r = add_row(s, y, ROW_H, NULL, h->name, sub, NULL, 0,
                                host_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        ui_label_dot(r.title, UI_SCREEN_W - 100, 34, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *dot = ui_obj_new(r.row, UI_SCREEN_W - 48, (ROW_H - 12) / 2, 12, 12);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, h->ready ? C_ACCENT : C_LINE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        y += ROW_H;
    }
    lv_obj_t *note = wrapped(s->host, TR(STR_WSYNC_NOTE), s, C_DIM, 24, y + 12,
                             UI_SCREEN_W - 48);
    lv_obj_update_layout(note);
    ui_obj_new(s->host, 0, y + 24 + lv_obj_get_height(note), 1, 24);
}

void refresh_web_sync(SettingsUI *s) {
    if (!s || s->page != PAGE_WEB_SYNC) return;
    if (s->web.running != s->web_rendered.running ||
        !web_sync_equal(&s->web, &s->web_rendered)) {
        settings_build_page(s);
        return;
    }
    const SettingsSyncRequest *r = &s->web.sync_request;
    SettingsSyncRequest *shown = &s->web_rendered.sync_request;
    if (s->pg.web_sync.detail &&
        (r->done != shown->done || r->total != shown->total)) {
        char detail[160];
        state_detail(r, detail, sizeof(detail));
        ui_label_set_if_changed(s->pg.web_sync.detail, detail);
        *shown = *r;
    }
}
