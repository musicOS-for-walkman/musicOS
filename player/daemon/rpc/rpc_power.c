/* core/rpc_power.c - power policy and session persistence over the control
 * plane.
 *
 * The daemon owns these settings now: a frontend reads them for its settings
 * pages and writes them here, and the device-side power state machine (Phase
 * 2b) applies them.  Values are clamped by the same power_config_clamp() the
 * player used, so a client cannot put the device into an unsafe state.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "shared/fsutil.h"

#include "daemon/core/session.h"
#include "shared/pathcfg.h"
#include "shared/power.h"
#include "daemon/power/power_json.h"

static char g_err_msg[96];

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void power_conf_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/power.conf", music_config_dir());
}

/* The field list lives in power_json.c so the frontend's settings bridge
 * cannot drift from the daemon again (auto_suspend used to be accepted here
 * but missing there: the switch bounced back to off). */
static void write_power(JsonWriter *out, const PowerConfig *cfg) {
    json_obj_open(out, NULL);
    power_config_to_json(cfg, out);
    json_obj_close(out);
}

static int m_power_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code,
                       const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    PowerConfig cfg;
    char path[320];
    power_conf_path(path, sizeof(path));
    if (power_config_load(path, &cfg) != 0) power_config_defaults(&cfg);
    write_power(out, &cfg);
    return 0;
}

/* Battery for the status bar: the frontend has no sysfs access (ADR-0098 D1),
 * so the gauge is part of the power state read. */
static int m_power_battery(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    PowerBattery b;
    memset(&b, 0, sizeof(b));
    b.capacity = -1;
    b.voltage_uv = -1;
    int ok = srv && srv->core ? 0 : 0;
    (void)ok;
    int have = (srv && srv->pm_battery) ? srv->pm_battery(srv->pm_ctx, &b) : -1;
    json_obj_open(out, NULL);
    json_bool(out, "present", have == 0 && b.present);
    json_int(out, "capacity", b.capacity);
    json_bool(out, "charging", b.charging != 0);
    json_int(out, "voltage_mv", b.voltage_uv > 0 ? b.voltage_uv / 1000 : -1);
    json_obj_close(out);
    return 0;
}

/* Whole-config write (the settings page edits several fields at once): save
 * and apply to the running daemon immediately, no 1 s file polling. */
static int m_power_set_config(RpcServer *srv, RpcClient *c,
                              const JsonVal *params, JsonWriter *out,
                              const char **code, const char **msg) {
    (void)c;
    PowerConfig cfg;
    char path[320];
    power_conf_path(path, sizeof(path));
    if (power_config_load(path, &cfg) != 0) power_config_defaults(&cfg);
    (void)power_config_apply_json(&cfg, params);
    power_config_clamp(&cfg);
    if (power_config_save(path, &cfg) != 0) {
        fail(code, msg, "IO_ERROR", "cannot write power.conf");
        return -1;
    }
    /* Apply now: the 1 s mtime re-read misses a second write in the same
     * second (fix review P1-12). */
    if (srv && srv->pm_apply) srv->pm_apply(srv->pm_ctx, &cfg);
    rpc_server_notify_dirty(srv, CORE_DIRTY_STATUS);
    write_power(out, &cfg);
    return 0;
}

static int m_power_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code,
                       const char **msg) {
    (void)srv; (void)c;
    char key[64];
    if (!json_str_to(params ? json_get(params, "key") : NULL, key,
                     sizeof(key))) {
        fail(code, msg, "BAD_PARAMS", "key is required");
        return -1;
    }
    const JsonVal *vv = params ? json_get(params, "value") : NULL;
    if (!vv) {
        fail(code, msg, "BAD_PARAMS", "value is required");
        return -1;
    }
    PowerConfig cfg;
    char path[320];
    power_conf_path(path, sizeof(path));
    if (power_config_load(path, &cfg) != 0) power_config_defaults(&cfg);
    if (power_config_parse(&cfg, key, (int)json_int_or(vv, 0)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s", key);
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = g_err_msg;
        return -1;
    }
    power_config_clamp(&cfg);
    if (power_config_save(path, &cfg) != 0) {
        fail(code, msg, "IO_ERROR", "cannot write power.conf");
        return -1;
    }
    /* Apply now: the 1 s mtime re-read misses a second write in the same
     * second (fix review P1-12). */
    if (srv->pm_apply) srv->pm_apply(srv->pm_ctx, &cfg);
    rpc_server_notify_dirty(srv, CORE_DIRTY_STATUS);
    write_power(out, &cfg);
    return 0;
}

static int m_session_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code,
                         const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    json_bool(out, "persist", session_enabled_get());
    json_int(out, "saved_track", srv->core->playback.song);
    json_obj_close(out);
    return 0;
}

static int m_session_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code,
                         const char **msg) {
    (void)c;
    const JsonVal *v = params ? json_get(params, "persist") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "persist is required");
        return -1;
    }
    int on = (int)json_int_or(v, 0);
    if (session_enabled_set(on) != 0) {
        fail(code, msg, "IO_ERROR", "cannot write session.conf");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_bool(out, "persist", session_enabled_get());
    json_obj_close(out);
    (void)srv;
    return 0;
}

/* Screen power handshake: ask the frontend to blank, wait (asynchronously) for
 * its ack, then report the result.  `wait_ms` bounds the ack; the daemon never
 * blocks the control plane on it. */
static int m_set_screen(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)c;
    const JsonVal *onv = params ? json_get(params, "on") : NULL;
    if (!onv) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(onv, 1);
    int wait = (int)json_int_or(params ? json_get(params, "wait_ms") : NULL, 500);
    if (wait < 0) wait = 0;
    if (wait > 5000) wait = 5000;
    char data[96];
    snprintf(data, sizeof(data), "{\"on\":%d}", on ? 1 : 0);
    rpc_server_request_ack(srv, on ? "power.screen_on" : "power.screen_off", data,
                           wait);
    json_obj_open(out, NULL);
    json_bool(out, "requested", 1);
    json_int(out, "wait_ms", wait);
    json_obj_close(out);
    return 0;
}

static int m_frontend_ack(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)c;
    char event[32];
    if (!json_str_to(params ? json_get(params, "event") : NULL, event,
                     sizeof(event))) {
        fail(code, msg, "BAD_PARAMS", "event is required");
        return -1;
    }
    /* Only the primary frontend may complete a panel/resume handshake; an
     * observer or a late ACK from another client must not (final review
     * P1-10). */
    if (!c->is_primary) {
        fail(code, msg, "ROLE_TAKEN", "only the primary frontend may ack");
        return -1;
    }
    unsigned id = (unsigned)json_int_or(params ? json_get(params, "id") : NULL, 0);
    int matched = rpc_server_ack(srv, event, id);
    if (matched && !strcmp(event, "power.suspend_resume") &&
        srv->pm_resume_ack)
        srv->pm_resume_ack(srv->pm_ctx);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_bool(out, "matched", matched);
    json_obj_close(out);
    return 0;
}

/* The shutdown prompt is a daemon decision shown by the frontend; a cancel
 * must tell the daemon, not just hide the widget (2026-12-03 review P1-09). */
static int m_power_dialog_closed(RpcServer *srv, RpcClient *c,
                                 const JsonVal *params, JsonWriter *out,
                                 const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    if (srv && srv->pm_dialog_close) srv->pm_dialog_close(srv->pm_ctx);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

/* Touch activity from the frontend: it owns the touch panel, so it reports
 * "the user touched the screen" and the daemon resets the idle timer. */
static int m_power_poke(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    /* Not in the poll whitelist, so dispatch bumps the activity sequence; the
     * counter lets the daemon tell touch (may wake) from key/RPC activity. */
    if (srv) {
        srv->touch_pokes++;
        /* Restore the backlight on this very call: the 100 ms policy tick was
         * still visible as "点一下要等一下才亮". */
        if (srv->pm_touch) srv->pm_touch(srv->pm_ctx);
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

/* Power off / reboot: the daemon owns the process tree, so the shell asks it
 * instead of spawning anything itself.  The actual work stays in the existing
 * `musicos-shutdown` script (unmount order, force paths). */
static int m_system_shutdown(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)srv; (void)c;
    char action[16];
    if (!json_str_to(params ? json_get(params, "action") : NULL, action,
                     sizeof(action)))
        snprintf(action, sizeof(action), "poweroff");
    if (strcmp(action, "poweroff") && strcmp(action, "reboot")) {
        fail(code, msg, "BAD_PARAMS", "action must be poweroff or reboot");
        return -1;
    }
    if (access("/usr/bin/musicos-shutdown", X_OK) != 0) {
        fail(code, msg, "NOT_SUPPORTED", "musicos-shutdown is device-only");
        return -1;
    }
    char *const argv[] = { (char *)"/usr/bin/musicos-shutdown", action, NULL };
    pid_t pid = proc_spawn("/usr/bin/musicos-shutdown", argv, PROC_SPAWN_QUIET);
    if (pid <= 0) {
        fail(code, msg, "IO_ERROR", "cannot start musicos-shutdown");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "action", action);
    json_obj_close(out);
    return 0;
}

/* USB mass-storage hand-over needs the gadget stack, which only the device
 * build has.  Keep the method visible so a frontend can feature-probe. */
static int m_enter_ums(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code,
                       const char **msg) {
    (void)srv; (void)c; (void)params;
    fail(code, msg, "NOT_SUPPORTED", "UMS needs the device gadget stack");
    (void)out;
    return -1;
}

/* Resolve a requested frontend id or path against the trusted manifest
 * (/etc/musicos/frontends.json, overrideable via $MUSICOS_FRONTEND_MANIFEST).
 * Arbitrary executable paths outside the manifest are rejected so a control
 * socket client cannot ask the root launcher to exec arbitrary binaries. */
static int resolve_manifest_frontend(const char *req, char *path_out,
                                     size_t path_cap, char *id_out,
                                     size_t id_cap) {
    const char *mpath = getenv("MUSICOS_FRONTEND_MANIFEST");
    if (!mpath || !*mpath) mpath = "/etc/musicos/frontends.json";
    char text[4096];
    int got = fsutil_read_text(mpath, text, sizeof(text));
    if (got <= 0) {
        /* Fallback when no manifest is installed: only the built-in shell. */
        if (!strcmp(req, "shell") || !strcmp(req, "/usr/bin/musicos-shell")) {
            snprintf(path_out, path_cap, "/usr/bin/musicos-shell");
            snprintf(id_out, id_cap, "shell");
            return 0;
        }
        return -1;
    }
    JsonVal nodes[512];
    JsonVal *root = json_parse(text, (size_t)got, nodes, 512);
    const JsonVal *list = root ? json_get(root, "frontends") : NULL;
    if (!list || list->type != JSON_ARR) return -1;
    for (const JsonVal *v = list->child; v; v = v->next) {
        char id[64] = "";
        char fpath[512] = "";
        (void)json_str_to(json_get(v, "id"), id, sizeof(id));
        if (!json_str_to(json_get(v, "path"), fpath, sizeof(fpath)) ||
            fpath[0] != '/')
            continue;
        if ((id[0] && !strcmp(req, id)) || !strcmp(req, fpath)) {
            snprintf(path_out, path_cap, "%s", fpath);
            snprintf(id_out, id_cap, "%s", id);
            return 0;
        }
    }
    return -1;
}

/* Ask the frontend supervisor to switch frontends (ADR-0098 D5).  Only
 * frontends registered in the manifest are accepted; the resolved canonical
 * path is written atomically to frontend.target and the launcher is poked
 * with SIGUSR1. */
int rpc_m_switch_frontend(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c;
    char req[512] = "";
    if (!json_str_to(params ? json_get(params, "id") : NULL, req, sizeof(req)) ||
        !req[0]) {
        if (!json_str_to(params ? json_get(params, "frontend") : NULL, req,
                         sizeof(req)) || !req[0]) {
            fail(code, msg, "BAD_PARAMS", "id or frontend is required");
            return -1;
        }
    }
    char target[512] = "";
    char matched_id[64] = "";
    if (resolve_manifest_frontend(req, target, sizeof(target),
                                  matched_id, sizeof(matched_id)) != 0) {
        fail(code, msg, "NOT_FOUND", "frontend is not registered in manifest");
        return -1;
    }
    struct stat st;
    if (stat(target, &st) != 0 || !S_ISREG(st.st_mode) ||
        access(target, X_OK) != 0) {
        fail(code, msg, "NOT_FOUND", "frontend is not an executable file");
        return -1;
    }
    const char *dir = getenv("MUSICOS_FRONTEND_TARGET");
    char path[600];
    snprintf(path, sizeof(path), "%s",
             (dir && *dir) ? dir : "/run/musicos/frontend.target");
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) {
        fail(code, msg, "IO_ERROR", "cannot write frontend.target");
        return -1;
    }
    fprintf(f, "%s\n", target);
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        fail(code, msg, "IO_ERROR", "cannot commit frontend.target");
        return -1;
    }
    int signaled = 0;
    const char *pidfile = getenv("MUSICOS_LAUNCHER_PID");
    if (!pidfile || !*pidfile) pidfile = "/run/musicos/ui-launcher.pid";
    FILE *pf = fopen(pidfile, "r");
    if (pf) {
        long pid = 0;
        if (fscanf(pf, "%ld", &pid) == 1 && pid > 1 &&
            kill((pid_t)pid, SIGUSR1) == 0)
            signaled = 1;
        fclose(pf);
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    if (matched_id[0]) json_str(out, "id", matched_id);
    json_str(out, "frontend", target);
    json_bool(out, "signaled", signaled);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_power_methods[] = {
    { "power.get", m_power_get },
    { "power.set", m_power_set },
    { "power.battery", m_power_battery },
    { "power.set_config", m_power_set_config },
    { "session.get", m_session_get },
    { "session.set", m_session_set },
    { "system.enter_ums", m_enter_ums },
    { "system.shutdown", m_system_shutdown },
    { "power.poke", m_power_poke },
    { "power.set_screen", m_set_screen },
    { "power.dialog_closed", m_power_dialog_closed },
    { "frontend.ack", m_frontend_ack },
    { NULL, NULL },
};
