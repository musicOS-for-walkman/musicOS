/* app_web_wiring.c - the Settings > Web & Sync page hooks (settings/page_web.c,
 * page_web_sync.c) and the service state and commands behind them.
 */
#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/app/app_peripherals.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "musicos_frontend/mf_commands.h"
#include "musicos_frontend/mf_view.h"
#include "shared/i18n.h"

#include <stdio.h>
#include <string.h>

void periph_web_status(PlayerUI *ui, SettingsWebStatus *st) {
    const MfView *v = ui && ui->mf ? mf_view(ui->mf) : NULL;
    memset(st, 0, sizeof(*st));
    snprintf(st->mode, sizeof(st->mode), "off");
    st->high_security = 1;
    st->port = 8080;
    if (!v || !v->web.present) return;
    const MfWebView *w = &v->web;
    st->available = w->available ? 1 : 0;
    snprintf(st->mode, sizeof(st->mode), "%s", w->mode[0] ? w->mode : "off");
    st->running = w->running ? 1 : 0;
    st->high_security = w->high_security ? 1 : 0;
    st->port = w->port > 0 ? w->port : 8080;
    snprintf(st->lan_ip, sizeof(st->lan_ip), "%s", w->lan_ip);
    snprintf(st->hostname, sizeof(st->hostname), "%s", w->hostname);
    snprintf(st->url, sizeof(st->url), "%s", w->url);
    snprintf(st->mdns_url, sizeof(st->mdns_url), "%s", w->mdns_url);
    st->pair_active = w->pair_active ? 1 : 0;
    snprintf(st->pair_code, sizeof(st->pair_code), "%s", w->pair_code);
    snprintf(st->pair_url, sizeof(st->pair_url), "%s", w->pair_url);
    st->pair_remaining_s = w->pair_remaining_s;
    st->lease_active = w->lease_active ? 1 : 0;
    st->lease_remaining_s = w->lease_remaining_s;
    st->quiescing = w->quiescing ? 1 : 0;
    (void)i18n_localize(w->error, st->error, sizeof(st->error));
    for (int i = 0; i < w->sync_host_count && i < SETTINGS_SYNC_HOSTS_MAX; i++) {
        const MfSyncHost *h = &w->sync_hosts[i];
        SettingsSyncHost *o = &st->sync_hosts[st->sync_host_count++];
        snprintf(o->id, sizeof(o->id), "%s", h->id);
        snprintf(o->name, sizeof(o->name), "%s", h->name);
        o->ready = h->ready ? 1 : 0;
        o->expired = h->expired ? 1 : 0;
        o->last_seen = h->last_seen;
    }
    const MfSyncRequest *r = &w->sync_request;
    SettingsSyncRequest *q = &st->sync_request;
    snprintf(q->host_id, sizeof(q->host_id), "%s", r->host_id);
    snprintf(q->name, sizeof(q->name), "%s", r->name);
    snprintf(q->state, sizeof(q->state), "%s", r->state);
    snprintf(q->reason, sizeof(q->reason), "%s", r->reason);
    snprintf(q->message, sizeof(q->message), "%s", r->message);
    q->done = r->done;
    q->total = r->total;
}

int periph_web_cmd(PlayerUI *ui, int kind, const char *arg, int flag) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    MfError rc;
    switch (kind) {
    case 0: rc = mf_cmd_web_set_mode(ui->mf, arg ? arg : "off", &op); break;
    case 1: rc = mf_cmd_web_set_high_security(ui->mf, flag != 0, &op); break;
    case 2: rc = mf_cmd_web_pair_start(ui->mf, &op); break;
    case 3: rc = mf_cmd_web_pair_stop(ui->mf, &op); break;
    case 4: rc = mf_cmd_web_revoke_all(ui->mf, &op); break;
    case 5: rc = mf_cmd_web_sync_request(ui->mf, arg, &op); break;
    default: return -1;
    }
    return rc == MF_OK ? 1 : -1;
}

void settings_get_web_cb(void *ctx, SettingsWebStatus *st) {
    periph_web_status((PlayerUI *)ctx, st);
}

int settings_web_set_mode_cb(void *ctx, const char *mode) {
    return periph_web_cmd((PlayerUI *)ctx, 0, mode, 0);
}

int settings_web_set_high_sec_cb(void *ctx, int on) {
    return periph_web_cmd((PlayerUI *)ctx, 1, NULL, on);
}

int settings_web_pair_start_cb(void *ctx) {
    return periph_web_cmd((PlayerUI *)ctx, 2, NULL, 0);
}

int settings_web_pair_stop_cb(void *ctx) {
    return periph_web_cmd((PlayerUI *)ctx, 3, NULL, 0);
}

int settings_web_revoke_all_cb(void *ctx) {
    return periph_web_cmd((PlayerUI *)ctx, 4, NULL, 0);
}

int settings_web_sync_cb(void *ctx, const char *host_id) {
    return periph_web_cmd((PlayerUI *)ctx, 5, host_id, 0);
}
