/* frontend/src/mf_web.c - Web/MCP HTTP service parser and command wrappers (ADR-0103).
 *
 * Kept separate from mf_domains.c / mf_commands_domains.c to stay well under
 * the A10 line limit and preserve A12 symbol hygiene (`mf_*` / `mf__*` only).
 */
#include "mf_internal.h"

#include <stdio.h>
#include <string.h>

static int32_t j_i32(const JsonVal *o, const char *k, int32_t def) {
    return (int32_t)json_int_or(json_get(o, k), def);
}

static bool j_bool(const JsonVal *o, const char *k, bool def) {
    const JsonVal *v = json_get(o, k);
    if (!v) return def;
    if (v->type == JSON_BOOL) return v->bval != 0;
    if (v->type == JSON_NUM) return v->num != 0.0;
    return def;
}

static void parse_sync(const JsonVal *root, MfWebView *out) {
    const JsonVal *hosts = json_get(root, "sync_hosts");
    const JsonVal *it = hosts && hosts->type == JSON_ARR ? hosts->child : NULL;
    for (; it && out->sync_host_count < MF_MAX_SYNC_HOSTS; it = it->next) {
        MfSyncHost *h = &out->sync_hosts[out->sync_host_count];
        mf__json_str(json_get(it, "id"), h->id, sizeof(h->id));
        if (!h->id[0]) continue;
        mf__json_str(json_get(it, "name"), h->name, sizeof(h->name));
        h->ready = j_bool(it, "ready", false);
        h->expired = j_bool(it, "expired", false);
        h->last_seen = (int64_t)json_int_or(json_get(it, "last_seen"), 0);
        out->sync_host_count++;
    }
    const JsonVal *r = json_get(root, "sync_request");
    MfSyncRequest *q = &out->sync_request;
    mf__json_str(json_get(r, "host_id"), q->host_id, sizeof(q->host_id));
    mf__json_str(json_get(r, "name"), q->name, sizeof(q->name));
    mf__json_str(json_get(r, "state"), q->state, sizeof(q->state));
    mf__json_str(json_get(r, "reason"), q->reason, sizeof(q->reason));
    mf__json_str(json_get(r, "message"), q->message, sizeof(q->message));
    q->done = j_i32(r, "done", 0);
    q->total = j_i32(r, "total", 0);
}

void mf__parse_web(const JsonVal *root, MfWebView *out) {
    if (!root || root->type != JSON_OBJ || !out) return;
    memset(out, 0, sizeof(*out));
    out->present = true;
    out->available = j_bool(root, "available", false);
    mf__json_str(json_get(root, "mode"), out->mode, sizeof(out->mode));
    if (!out->mode[0]) snprintf(out->mode, sizeof(out->mode), "off");
    out->running = j_bool(root, "running", false);
    out->high_security = j_bool(root, "high_security", true);
    out->port = j_i32(root, "port", 8080);
    mf__json_str(json_get(root, "lan_ip"), out->lan_ip, sizeof(out->lan_ip));
    mf__json_str(json_get(root, "hostname"), out->hostname, sizeof(out->hostname));
    mf__json_str(json_get(root, "url"), out->url, sizeof(out->url));
    mf__json_str(json_get(root, "mdns_url"), out->mdns_url, sizeof(out->mdns_url));
    out->pair_active = j_bool(root, "pair_active", false);
    mf__json_str(json_get(root, "pair_code"), out->pair_code, sizeof(out->pair_code));
    mf__json_str(json_get(root, "pair_url"), out->pair_url, sizeof(out->pair_url));
    out->pair_remaining_s = j_i32(root, "pair_remaining_s", 0);
    out->confirm_pending = j_bool(root, "confirm_pending", false);
    mf__json_str(json_get(root, "confirm_id"), out->confirm_id, sizeof(out->confirm_id));
    mf__json_str(json_get(root, "confirm_kind"), out->confirm_kind, sizeof(out->confirm_kind));
    mf__json_str(json_get(root, "confirm_name"), out->confirm_name, sizeof(out->confirm_name));
    mf__json_str(json_get(root, "confirm_scopes"), out->confirm_scopes, sizeof(out->confirm_scopes));
    mf__json_str(json_get(root, "confirm_code"), out->confirm_code, sizeof(out->confirm_code));
    mf__json_str(json_get(root, "confirm_source"), out->confirm_source, sizeof(out->confirm_source));
    out->confirm_remaining_s = j_i32(root, "confirm_remaining_s", 0);
    out->lease_active = j_bool(root, "lease_active", false);
    out->lease_remaining_s = j_i32(root, "lease_remaining_s", 0);
    out->quiescing = j_bool(root, "quiescing", false);
    mf__json_str(json_get(root, "error"), out->error, sizeof(out->error));
    parse_sync(root, out);
}

void mf__apply_web_event(MfClient *mf, const JsonVal *data) {
    if (!mf || !data) return;
    mf__parse_web(data, &mf->view.web);
    mf->view.dirty |= MF_DIRTY_WEB;
    mf__emit_ext(mf, MF_EXT_WEB, MF_DIRTY_WEB);
}

void mf__apply_web_confirm_event(MfClient *mf, uint32_t seq,
                                 const JsonVal *data) {
    if (!mf || !data || data->type != JSON_OBJ) return;
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_WEB_CONFIRM;
    ev.seq = seq;
    mf__json_str(json_get(data, "confirm_id"), ev.u.web_confirm.confirm_id,
                 sizeof(ev.u.web_confirm.confirm_id));
    mf__json_str(json_get(data, "kind"), ev.u.web_confirm.kind,
                 sizeof(ev.u.web_confirm.kind));
    mf__json_str(json_get(data, "name"), ev.u.web_confirm.name,
                 sizeof(ev.u.web_confirm.name));
    mf__json_str(json_get(data, "scopes"), ev.u.web_confirm.scopes,
                 sizeof(ev.u.web_confirm.scopes));
    mf__json_str(json_get(data, "code"), ev.u.web_confirm.code,
                 sizeof(ev.u.web_confirm.code));
    mf__json_str(json_get(data, "source"), ev.u.web_confirm.source,
                 sizeof(ev.u.web_confirm.source));
    ev.u.web_confirm.ttl_s = j_i32(data, "ttl_s", 60);

    MfWebView *w = &mf->view.web;
    w->present = true;
    w->confirm_pending = true;
    snprintf(w->confirm_id, sizeof(w->confirm_id), "%s", ev.u.web_confirm.confirm_id);
    snprintf(w->confirm_kind, sizeof(w->confirm_kind), "%s", ev.u.web_confirm.kind);
    snprintf(w->confirm_name, sizeof(w->confirm_name), "%s", ev.u.web_confirm.name);
    snprintf(w->confirm_scopes, sizeof(w->confirm_scopes), "%s", ev.u.web_confirm.scopes);
    snprintf(w->confirm_code, sizeof(w->confirm_code), "%s", ev.u.web_confirm.code);
    snprintf(w->confirm_source, sizeof(w->confirm_source), "%s", ev.u.web_confirm.source);
    w->confirm_remaining_s = ev.u.web_confirm.ttl_s;
    mf->view.dirty |= MF_DIRTY_WEB;
    mf__emit(mf, &ev);
}

MfError mf_cmd_web_set_mode(MfClient *mf, const char *mode, MfOpId *op_out) {
    if (!mode || !mode[0]) return MF_ERR_INVALID_ARG;
    char extra[64];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "mode", mode);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "web.set_mode", doc, op_out);
}

MfError mf_cmd_web_set_high_security(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%s}", on ? "true" : "false");
    return mf__command(mf, "web.set_high_security", extra, op_out);
}

MfError mf_cmd_web_pair_start(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "web.pair_start", "{}", op_out);
}

MfError mf_cmd_web_pair_stop(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "web.pair_stop", "{}", op_out);
}

MfError mf_cmd_web_confirm_decide(MfClient *mf, const char *confirm_id,
                                  bool approved, MfOpId *op_out) {
    char extra[160];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    if (confirm_id && confirm_id[0]) json_str(&w, "confirm_id", confirm_id);
    json_bool(&w, "approved", approved ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "web.confirm_decide", doc, op_out);
}

MfError mf_cmd_web_revoke_all(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "web.revoke_all", "{}", op_out);
}

MfError mf_cmd_web_sync_request(MfClient *mf, const char *host_id,
                                MfOpId *op_out) {
    char extra[128];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "action", host_id ? "start" : "cancel");
    if (host_id) json_str(&w, "host_id", host_id);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "web.sync_request", doc, op_out);
}
