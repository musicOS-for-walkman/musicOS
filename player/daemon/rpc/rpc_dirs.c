/* core/rpc_dirs.c - library directory ignore flags (ADR-0098 Phase 2c).
 *
 * The flags live in the library database, so the browser's "ignore this
 * directory" action has to go through the daemon: the shell only mirrors the
 * list.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>

#include "daemon/rpc/rpc_internal.h"
#include "daemon/library/dirconfig.h"
#include "daemon/library/library.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

int rpc_m_library_dirs(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    static char paths[256][DIRCONFIG_PATH_MAX];
    int n = library_list_ignored(paths, 256);
    if (n < 0) n = 0;
    json_obj_open(out, NULL);
    json_int(out, "count", n);
    json_arr_open(out, "ignored");
    for (int i = 0; i < n; i++) json_str(out, NULL, paths[i]);
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

int rpc_m_library_set_dir_ignored(RpcServer *srv, RpcClient *c,
                                  const JsonVal *params, JsonWriter *out,
                                  const char **code, const char **msg) {
    (void)srv; (void)c;
    char path[DIRCONFIG_PATH_MAX];
    if (!json_str_to(params ? json_get(params, "path") : NULL, path,
                     sizeof(path)) || !path[0]) {
        fail(code, msg, "BAD_PARAMS", "path is required");
        return -1;
    }
    const JsonVal *onv = params ? json_get(params, "on") : NULL;
    if (!onv || (onv->type != JSON_BOOL && onv->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "on must be a boolean");
        return -1;
    }
    int on = (onv->type == JSON_BOOL ? onv->bval : onv->num != 0) ? 1 : 0;
    /* Use the domain entry point, not dirconfig directly: it updates the
     * tracks table and reloads the in-memory library so the ignore takes
     * effect immediately (legacy settings page contract, P1-07). */
    if (library_set_dir_ignored(path, on) != 0) {
        fail(code, msg, "IO_ERROR", "cannot update the library database");
        return -1;
    }
    json_obj_open(out, NULL);
    json_str(out, "path", path);
    json_bool(out, "ignored", dirconfig_effective(path) != 0);
    json_int(out, "count", library_list_ignored(NULL, 0));
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_dirs_methods[] = {
    { "library.dirs", rpc_m_library_dirs },
    { "library.set_dir_ignored", rpc_m_library_set_dir_ignored },
    { NULL, NULL }
};
