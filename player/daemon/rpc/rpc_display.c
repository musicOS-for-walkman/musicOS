/* core/rpc_display.c - display/GPU scene switches over the control plane.
 *
 * The settings page edits these; in the split stack the daemon owns the config
 * file so the frontend does not need to know the data directory at all.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>

#include "daemon/rpc/rpc_internal.h"
#include "shared/display_config.h"
#include "shared/pathcfg.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void write_display(JsonWriter *out, const DisplayConfig *c) {
    json_obj_open(out, NULL);
    json_int(out, "hw_accel", c->hw_accel);
    json_int(out, "home", c->home);
    json_int(out, "browser", c->browser);
    json_int(out, "playlist", c->playlist);
    json_int(out, "settings", c->settings);
    json_int(out, "visualizer", c->visualizer);
    json_obj_close(out);
}

static void conf_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/display.conf", music_config_dir());
}

int rpc_m_display_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    DisplayConfig cfg;
    char path[320];
    display_config_defaults(&cfg);
    conf_path(path, sizeof(path));
    (void)display_config_load(path, &cfg);
    display_config_clamp(&cfg);
    write_display(out, &cfg);
    return 0;
}

int rpc_m_display_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    DisplayConfig cfg;
    char path[320];
    display_config_defaults(&cfg);
    conf_path(path, sizeof(path));
    (void)display_config_load(path, &cfg);
    static const char *const keys[] = { "hw_accel", "home", "browser",
                                        "playlist", "settings", "visualizer",
                                        NULL };
    int *fields[] = { &cfg.hw_accel,    &cfg.home,    &cfg.browser,
                      &cfg.playlist,    &cfg.settings, &cfg.visualizer };
    for (int i = 0; keys[i]; i++) {
        const JsonVal *v = params ? json_get(params, keys[i]) : NULL;
        if (!v) continue;
        if (v->type != JSON_NUM && v->type != JSON_BOOL) {
            fail(code, msg, "BAD_PARAMS", keys[i]);
            return -1;
        }
        *fields[i] = v->type == JSON_BOOL ? v->bval : (int)v->num;
    }
    display_config_clamp(&cfg);
    if (display_config_save(path, &cfg) != 0) {
        fail(code, msg, "IO_ERROR", "cannot write display.conf");
        return -1;
    }
    write_display(out, &cfg);
    return 0;
}

const RpcMethod rpc_display_methods[] = {
    { "display.get", rpc_m_display_get },
    { "display.set", rpc_m_display_set },
    { NULL, NULL }
};
