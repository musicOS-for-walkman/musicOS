/* core/rpc_events.c - state snapshot and the v1 event fan-out.
 *
 * `state.snapshot` and the pushed events must describe the same state: both
 * are generated here from the live PlayerCore, so a frontend that applies the
 * snapshot and then follows the events cannot drift.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/mix.h"
#include "daemon/core/queue.h"
#include "daemon/core/settings.h"
#include "daemon/core/snapshot.h"
#include "shared/wire/tap_shm.h"
#include "daemon/library/library.h"

#define PANEL_W 480

#if defined(MUSICOS_DEVICE_WM1A)
#define PANEL_H 854
#define DEVICE_NAME "wm1a"
#elif defined(MUSICOS_DEVICE_ZX300A)
#define PANEL_H 800
#define DEVICE_NAME "zx300a"
#else
#define PANEL_H 800
#define DEVICE_NAME "host"
#endif



void rpc_server_set_power_snapshot(RpcServer *srv, void *ctx,
                                   void (*write)(void *ctx, JsonWriter *w)) {
    if (!srv) return;
    srv->ps_ctx = ctx;
    srv->ps_write = write;
}

void rpc_write_session_generation(RpcServer *srv, JsonWriter *w) {
    char id[24];
    snprintf(id, sizeof(id), "%016llx",
             (unsigned long long)(srv ? srv->instance_id : 0));
    json_obj_open(w, "session_generation");
    json_str(w, "daemon_instance", id);
    json_int(w, "library_generation", (long long)library_generation());
    json_int(w, "queue_epoch", (long long)srv->core->queue.queue_epoch);
    json_obj_close(w);
}

void rpc_write_snapshot(RpcServer *srv, RpcClient *c, JsonWriter *w) {
    if (!srv) return;
    core_write_snapshot(srv->core, w);
    json_str(w, "shm_tap_path", srv->shm_tap_path);
    json_str(w, "shm_scope_path", srv->shm_scope_path);
    int sfx_ok = c && c->is_primary && srv->shm_sfx_path[0];
    json_str(w, "shm_sfx_path", sfx_ok ? srv->shm_sfx_path : "");
    json_int(w, "sfx_epoch",
             (sfx_ok && srv->sfx_epoch_get)
                 ? (long long)srv->sfx_epoch_get(srv->sfx_ctx) : 0);
    json_int(w, "protocol_version", RPC_PROTOCOL_VERSION);
    json_int(w, "seq", c ? c->event_seq : srv->seq);
    rpc_write_session_generation(srv, w);
    if (srv->ps_write) {
        json_obj_open(w, "power");
        srv->ps_write(srv->ps_ctx, w);
        json_obj_close(w);
    }
}

/* ---- events ---------------------------------------------------------- */

static void emit_playback_state(RpcServer *srv) {
    char buf[640];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    core_write_playback(srv->core, &w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(srv, "playback.state", doc);
}

static void emit_position(RpcServer *srv) {
    char buf[160];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "position_ms", (long long)srv->core->playback.elapsed * 1000);
    json_int(&w, "duration_ms", (long long)srv->core->playback.duration * 1000);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(srv, "playback.position", doc);
}

static void emit_queue(RpcServer *srv) {
    /* Full row list (see core_write_queue): ~350 KiB at LIBRARY_MAX_TRACKS,
     * too much for the stack. */
    size_t cap = 2048 + (size_t)LIBRARY_MAX_TRACKS * 8;
    char *buf = malloc(cap);
    if (!buf) return;
    JsonWriter w;
    json_init(&w, buf, cap);
    json_obj_open(&w, NULL);
    core_write_queue(srv->core, &w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(srv, "queue.changed", doc);
    free(buf);
}

static void emit_volume(RpcServer *srv) {
    char buf[192];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "value", srv->core->volume);
    json_int(&w, "loudness", audio_loudness_enabled());
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(srv, "volume.changed", doc);
}

void rpc_server_notify_dirty(RpcServer *srv, unsigned dirty) {
    if (!srv) return;
    if (dirty & (CORE_DIRTY_TRACK | CORE_DIRTY_PLAY | CORE_DIRTY_CLEARED |
                 CORE_DIRTY_MODE | CORE_DIRTY_STATUS))
        emit_playback_state(srv);
    if (dirty & CORE_DIRTY_PROGRESS) emit_position(srv);
    if (dirty & CORE_DIRTY_QUEUE) emit_queue(srv);
    if (dirty & CORE_DIRTY_VOLUME) emit_volume(srv);
}
