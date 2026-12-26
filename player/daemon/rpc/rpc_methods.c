/* core/rpc_methods.c - the v1 method table (ADR-0098 D3).
 *
 * Every handler is a thin adapter over a core_* / library / settings call: the
 * daemon must never grow a second implementation of a decision that already
 * lives in core/.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daemon/audio/audio.h"
#include <sys/stat.h>
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/mix.h"
#include "daemon/core/playback.h"
#include "daemon/core/queue.h"
#include "daemon/core/route.h"
#include "daemon/core/settings.h"
#include "shared/wire/tap_shm.h"
#include "daemon/audio/mix.h"
#include "daemon/core/artwork.h"
#include "shared/pathcfg.h"
#include "daemon/library/library.h"

/* ---- helpers --------------------------------------------------------- */

static void ok_obj(JsonWriter *out, int ok) {
    json_obj_open(out, NULL);
    json_bool(out, "ok", ok);
    json_obj_close(out);
}

/* Error messages must stay valid after the handler returns: a handler that
 * echoes a caller-supplied key formats it here instead of pointing at its own
 * stack buffer. */
static char g_err_msg[192];

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static const char *fail_fmt(const char *code, const char **msg, const char *fmt,
                            const char *arg) {
    snprintf(g_err_msg, sizeof(g_err_msg), fmt, arg);
    if (msg) *msg = g_err_msg;
    return code;
}

static const char *mode_from_string(const char *name) {
    if (!name) return NULL;
    if (!strcmp(name, "pause")) return "pause";
    if (!strcmp(name, "seq")) return "seq";
    if (!strcmp(name, "shuffle")) return "shuffle";
    if (!strcmp(name, "one")) return "one";
    return NULL;
}

static int mode_to_enum(const char *name) {
    if (!name) return -1;
    if (!strcmp(name, "pause")) return MODE_PAUSE;
    if (!strcmp(name, "seq")) return MODE_SEQ;
    if (!strcmp(name, "shuffle")) return MODE_SHUFFLE;
    if (!strcmp(name, "one")) return MODE_ONE;
    return -1;
}

/* ---- session.* ------------------------------------------------------- */

static void apply_subscribe(RpcClient *c, const JsonVal *sub) {
    c->subscribe_all = 0;
    c->sub_count = 0;
    if (!sub || sub->type != JSON_ARR) return;
    for (const JsonVal *v = sub->child; v; v = v->next) {
        char ev[32];
        if (!json_str_to(v, ev, sizeof(ev)) || !ev[0]) continue;
        if (!strcmp(ev, "*")) {
            c->subscribe_all = 1;
            continue;
        }
        int dup = 0;
        for (int i = 0; i < c->sub_count; i++) {
            if (!strcmp(c->subs[i], ev)) {
                dup = 1;
                break;
            }
        }
        if (!dup && c->sub_count < RPC_MAX_SUBS)
            snprintf(c->subs[c->sub_count++], sizeof(c->subs[0]), "%s", ev);
    }
}

static int m_hello(RpcServer *srv, RpcClient *c, const JsonVal *params,
                   JsonWriter *out, const char **code, const char **msg) {
    if (c->greeted) {
        fail(code, msg, "BAD_REQUEST",
             "session.hello already completed on this connection");
        return -1;
    }
    char role[16] = "";
    char who[64] = "";
    if (params) json_str_to(json_get(params, "role"), role, sizeof(role));
    if (params) json_str_to(json_get(params, "client"), who, sizeof(who));

    /* Validate before mutating the session: a rejected hello must not leave
     * the connection half-registered as primary (2026-12-03 split review
     * P1-11). */
    /* v2 is the only wire protocol: an absent or different version is a
     * hard handshake failure, never a downgrade (spec V03). */
    const JsonVal *ver = params ? json_get(params, "protocol_version") : NULL;
    if (!ver || ver->type != JSON_NUM || ver->num != (double)RPC_PROTOCOL_VERSION ||
        !ver->str || ver->len != 1 || ver->str[0] != '2') {
        /* Reject floats/strings too: 2.5 must not be truncated to 2. */
        fail(code, msg, "PROTOCOL_UNSUPPORTED",
             "protocol 2 is required (exact integer)");
        return -1;
    }
    const JsonVal *subv = params ? json_get(params, "subscribe") : NULL;
    if (!who[0] || !role[0] || !subv || subv->type != JSON_ARR) {
        fail(code, msg, "BAD_PARAMS",
             "client, role and subscribe array are required");
        return -1;
    }
    int want_primary = !strcmp(role, "primary");
    int want_webd = !strcmp(role, "webd");
    if (!want_primary && !want_webd && strcmp(role, "observer") &&
        strcmp(role, "controller")) {
        fail(code, msg, "BAD_PARAMS",
             "role must be primary/observer/controller/webd");
        return -1;
    }
    if (want_webd) {
        /* ADR-0103 D1: verify peer UID via SO_PEERCRED before granting the
         * restricted `webd` service role. */
        const char *env_uid = getenv("MUSICOS_WEBD_UID");
        if (env_uid && env_uid[0]) {
            unsigned want_uid = (unsigned)strtoul(env_uid, NULL, 10);
            if (!c->has_peer_cred || c->peer_uid != want_uid) {
                fail(code, msg, "ROLE_TAKEN", "peer UID not authorized for webd role");
                return -1;
            }
        } else {
#ifdef MUSICOS_DEVICE
            if (!c->has_peer_cred || (c->peer_uid != 3020u && c->peer_uid != 0u)) {
                fail(code, msg, "ROLE_TAKEN", "peer UID not authorized for webd role");
                return -1;
            }
#else
            if (c->fd >= 0 && (!c->has_peer_cred ||
                               (c->peer_uid != (unsigned)geteuid() &&
                                c->peer_uid != 3020u))) {
                fail(code, msg, "ROLE_TAKEN", "peer UID not authorized for webd role");
                return -1;
            }
#endif
        }
    }
    /* Exactly one primary frontend drives screen handshakes and input grab. */
    if (want_primary && rpc_server_has_primary(srv)) {
        fail(code, msg, "ROLE_TAKEN", "another primary frontend is connected");
        return -1;
    }

    c->greeted = 1;
    c->role = want_primary ? RPC_ROLE_PRIMARY
            : want_webd    ? RPC_ROLE_WEBD
            : !strcmp(role, "controller") ? RPC_ROLE_CONTROLLER
            : RPC_ROLE_OBSERVER;
    c->is_primary = want_primary;
    apply_subscribe(c, subv);
    json_obj_open(out, NULL);
    rpc_write_snapshot(srv, c, out);   /* hello carries the full state */
    json_obj_close(out);
    (void)who;
    return 0;
}

static int m_ping(RpcServer *srv, RpcClient *c, const JsonVal *params,
                  JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "uptime_ms", (long long)(core_now_ms() - srv->started_ms));
    json_obj_close(out);
    return 0;
}

static int m_subscribe(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)code; (void)msg;
    const JsonVal *sub = params ? json_get(params, "subscribe") : NULL;
    apply_subscribe(c, sub);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_bool(out, "all", c->subscribe_all);
    json_int(out, "count", c->sub_count);
    json_obj_close(out);
    return 0;
}

/* ---- state.* --------------------------------------------------------- */

static int m_snapshot(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    rpc_write_snapshot(srv, c, out);
    json_obj_close(out);
    return 0;
}

/* ---- playback.* ------------------------------------------------------ */

static int m_play(RpcServer *srv, RpcClient *c, const JsonVal *params,
                  JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    core_set_playing(srv->core, 1);
    ok_obj(out, 1);
    return 0;
}

static int m_pause(RpcServer *srv, RpcClient *c, const JsonVal *params,
                   JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    core_set_playing(srv->core, 0);
    ok_obj(out, 1);
    return 0;
}

static int m_toggle(RpcServer *srv, RpcClient *c, const JsonVal *params,
                    JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    core_toggle_play(srv->core);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_bool(out, "playing", srv->core->playback.playing);
    json_obj_close(out);
    return 0;
}

static int m_stop(RpcServer *srv, RpcClient *c, const JsonVal *params,
                  JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    core_stop(srv->core);
    ok_obj(out, 1);
    return 0;
}

static int m_next(RpcServer *srv, RpcClient *c, const JsonVal *params,
                  JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    core_next_delta(srv->core, 1);
    ok_obj(out, 1);
    return 0;
}

static int m_prev(RpcServer *srv, RpcClient *c, const JsonVal *params,
                  JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    core_next_delta(srv->core, -1);
    ok_obj(out, 1);
    return 0;
}

static int m_seek(RpcServer *srv, RpcClient *c, const JsonVal *params,
                  JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    long long ms = json_int_or(params ? json_get(params, "position_ms") : NULL,
                               -1);
    if (ms < 0) {
        fail(code, msg, "BAD_PARAMS", "position_ms is required");
        return -1;
    }
    core_seek_to(srv->core, (int)(ms / 1000));
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "position_ms", (long long)srv->core->playback.elapsed * 1000);
    json_obj_close(out);
    return 0;
}

static int m_set_mode(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    const JsonVal *mv = params ? json_get(params, "mode") : NULL;
    int mode = -1;
    if (mv && mv->type == JSON_NUM) mode = (int)mv->num;
    else {
        char name[16];
        if (json_str_to(mv, name, sizeof(name))) {
            if (!mode_from_string(name)) {
                fail(code, msg, "BAD_PARAMS", "unknown mode");
                return -1;
            }
            mode = mode_to_enum(name);
        }
    }
    if (mode < 0 || mode >= MODE_COUNT) {
        fail(code, msg, "BAD_PARAMS", "mode is required");
        return -1;
    }
    core_set_mode(srv->core, mode);
    ok_obj(out, 1);
    return 0;
}

/* ---- volume.* / route.* --------------------------------------------- */

static int m_volume_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    json_int(out, "value", srv->core->volume);
    json_int(out, "loudness", audio_loudness_enabled());
    json_int(out, "mix_active", audio_mix_active());
    json_obj_close(out);
    return 0;
}

static int m_volume_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    long long v = json_int_or(params ? json_get(params, "value") : NULL, -1);
    if (v < 0) {
        fail(code, msg, "BAD_PARAMS", "value is required");
        return -1;
    }
    core_set_volume(srv->core, (int)v);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "value", srv->core->volume);
    json_obj_close(out);
    return 0;
}

static int m_volume_step(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code,
                         const char **msg) {
    (void)c;
    int dir = (int)json_int_or(params ? json_get(params, "dir") : NULL, 0);
    if (dir != 1 && dir != -1) {
        fail(code, msg, "BAD_PARAMS", "dir must be 1 or -1");
        return -1;
    }
    core_adjust_volume(srv->core, dir);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "value", srv->core->volume);
    json_obj_close(out);
    return 0;
}

static int m_volume_loudness(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)srv;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int rc = core_settings_set("sound.loudness", (int)json_int_or(v, 0));
    if (rc != 1) {
        fail(code, msg, rc == 0 ? "BAD_PARAMS" : "IO_ERROR", "cannot apply");
        return -1;
    }
    (void)c;
    ok_obj(out, 1);
    return 0;
}

/* ---- settings.* ------------------------------------------------------ */

static int m_settings_schema(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    json_arr_open(out, "settings");
    int n = core_settings_count();
    for (int i = 0; i < n; i++) {
        const CoreSetting *p = core_settings_at(i);
        if (!p) continue;
        json_obj_open(out, NULL);
        json_str(out, "group", p->group);
        json_str(out, "key", p->key);
        json_str(out, "title", p->title ? p->title : "");
        json_str(out, "type",
                 p->type == SETTINGS_BOOL ? "bool"
                 : p->type == SETTINGS_INT ? "int" : "enum");
        json_int(out, "min", p->min);
        json_int(out, "max", p->max);
        if (p->type == SETTINGS_ENUM_INT && p->values) {
            json_arr_open(out, "values");
            for (int k = 0; k < p->nvalues; k++) json_int(out, NULL, p->values[k]);
            json_arr_close(out);
            json_arr_open(out, "labels");
            for (int k = 0; k < p->nvalues; k++)
                json_str(out, NULL, (p->labels && p->labels[k]) ? p->labels[k] : "");
            json_arr_close(out);
        }
        int cur = 0;
        if (core_settings_get(p->key, &cur) == 1) json_int(out, "value", cur);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
    (void)srv;
    return 0;
}

static int m_settings_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c;
    char key[96];
    if (!json_str_to(params ? json_get(params, "key") : NULL, key, sizeof(key))) {
        fail(code, msg, "BAD_PARAMS", "key is required");
        return -1;
    }
    int v = 0;
    int rc = core_settings_get(key, &v);
    if (rc == 0) {
        (void)fail_fmt("NOT_FOUND", msg, "%s", key);
        if (code) *code = "NOT_FOUND";
        return -1;
    }
    if (rc < 0) {
        (void)fail_fmt("NOT_READABLE", msg, "%s", key);
        if (code) *code = "NOT_READABLE";
        return -1;
    }
    json_obj_open(out, NULL);
    json_str(out, "key", key);
    json_int(out, "value", v);
    json_obj_close(out);
    return 0;
}

static int m_settings_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)c;
    char key[96];
    if (!json_str_to(params ? json_get(params, "key") : NULL, key, sizeof(key))) {
        fail(code, msg, "BAD_PARAMS", "key is required");
        return -1;
    }
    const JsonVal *v = params ? json_get(params, "value") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "value is required");
        return -1;
    }
    int rc = core_settings_set(key, (int)json_int_or(v, 0));
    if (rc == 0) {
        fail(code, msg, "BAD_PARAMS", "unknown key or out of range");
        return -1;
    }
    if (rc < 0) {
        fail(code, msg, "IO_ERROR", "write failed");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "key", key);
    json_obj_close(out);
    (void)srv;
    return 0;
}

/* ---- library.* / system.* ------------------------------------------- */

static int m_library_stats(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    json_obj_open(out, NULL);
    json_int(out, "tracks", library_count());
    json_int(out, "visible", library_visible_count());
    json_int(out, "scanning", library_scanning());
    json_int(out, "scan_done", scan_done);
    json_int(out, "scan_total", scan_total);
    json_obj_close(out);
    return 0;
}

static int m_system_info(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code,
                         const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    json_int(out, "protocol_version", RPC_PROTOCOL_VERSION);
    json_int(out, "pid", (long long)getpid());
    json_int(out, "uptime_ms", (long long)(core_now_ms() - srv->started_ms));
    json_int(out, "clients", srv->count);
    json_int(out, "primary", rpc_server_has_primary(srv));
    json_str(out, "shm_tap_path", srv->shm_tap_path);
    json_str(out, "shm_scope_path", srv->shm_scope_path);
    json_obj_close(out);
    return 0;
}

/* ---- table ----------------------------------------------------------- */

static const RpcMethod k_methods[] = {
    { "session.hello", m_hello },
    { "session.ping", m_ping },
    { "session.subscribe", m_subscribe },
    { "state.snapshot", m_snapshot },
    { "playback.play", m_play },
    { "playback.pause", m_pause },
    { "playback.toggle", m_toggle },
    { "playback.stop", m_stop },
    { "playback.next", m_next },
    { "playback.prev", m_prev },
    { "playback.seek", m_seek },
    { "playback.set_mode", m_set_mode },
    { "volume.get", m_volume_get },
    { "volume.set", m_volume_set },
    { "volume.step", m_volume_step },
    { "volume.set_loudness", m_volume_loudness },
    { "settings.schema", m_settings_schema },
    { "settings.get", m_settings_get },
    { "settings.set", m_settings_set },
    { "route.get", rpc_m_route_get },
    { "route.set_mix", rpc_m_route_set_mix },
    { "audio.set_mix", rpc_m_audio_set_mix },
    { "audio.set_mix_format", rpc_m_audio_set_mix_format },
    { "library.stats", m_library_stats },
    { "library.list", rpc_m_library_list },
    { "library.scan", rpc_m_library_scan },
    { "library.rebuild", rpc_m_library_rebuild },
    { "library.playlists", rpc_m_playlist_list },
    { "library.playlist_tracks", rpc_m_playlist_tracks },
    { "library.playlist_refresh", rpc_m_playlist_refresh },
    { "library.scan_status", rpc_m_library_scan_status },
    { "artwork.resolve", rpc_m_artwork_resolve },
    { "loudness.get", rpc_m_loudness_get },
    { "loudness.request", rpc_m_loudness_request },
    { "system.info", m_system_info },
    { "system.op_result", rpc_m_system_op_result },
    { "system.switch_frontend", rpc_m_switch_frontend },
    /* rpc_power.c fragment is spliced in by rpc_find_method(). */
};

const RpcMethod *rpc_find_method(const char *method) {
    if (!method) return NULL;
    for (size_t i = 0; i < sizeof(k_methods) / sizeof(k_methods[0]); i++)
        if (!strcmp(k_methods[i].method, method)) return &k_methods[i];
    for (size_t i = 0; rpc_power_methods[i].method; i++)
        if (!strcmp(rpc_power_methods[i].method, method))
            return &rpc_power_methods[i];
    for (size_t i = 0; rpc_bt_methods[i].method; i++)
        if (!strcmp(rpc_bt_methods[i].method, method))
            return &rpc_bt_methods[i];
    for (size_t i = 0; rpc_wifi_methods[i].method; i++)
        if (!strcmp(rpc_wifi_methods[i].method, method))
            return &rpc_wifi_methods[i];
    for (size_t i = 0; rpc_airplay_methods[i].method; i++)
        if (!strcmp(rpc_airplay_methods[i].method, method))
            return &rpc_airplay_methods[i];
    for (size_t i = 0; rpc_web_methods[i].method; i++)
        if (!strcmp(rpc_web_methods[i].method, method))
            return &rpc_web_methods[i];
    for (size_t i = 0; rpc_usbdac_methods[i].method; i++)
        if (!strcmp(rpc_usbdac_methods[i].method, method))
            return &rpc_usbdac_methods[i];
    for (size_t i = 0; rpc_eq_methods[i].method; i++)
        if (!strcmp(rpc_eq_methods[i].method, method))
            return &rpc_eq_methods[i];
    for (size_t i = 0; rpc_btsink_methods[i].method; i++)
        if (!strcmp(rpc_btsink_methods[i].method, method))
            return &rpc_btsink_methods[i];
    for (size_t i = 0; rpc_storage_methods[i].method; i++)
        if (!strcmp(rpc_storage_methods[i].method, method))
            return &rpc_storage_methods[i];
    for (size_t i = 0; rpc_dirs_methods[i].method; i++)
        if (!strcmp(rpc_dirs_methods[i].method, method))
            return &rpc_dirs_methods[i];
    for (size_t i = 0; rpc_queue_methods[i].method; i++)
        if (!strcmp(rpc_queue_methods[i].method, method))
            return &rpc_queue_methods[i];
    for (size_t i = 0; rpc_display_methods[i].method; i++)
        if (!strcmp(rpc_display_methods[i].method, method))
            return &rpc_display_methods[i];
    for (size_t i = 0; rpc_region_methods[i].method; i++)
        if (!strcmp(rpc_region_methods[i].method, method))
            return &rpc_region_methods[i];
    return NULL;
}
