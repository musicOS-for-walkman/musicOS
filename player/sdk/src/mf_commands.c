/* frontend/src/mf_commands.c - user intent -> queued wire requests
 * (ADR-0100 D2.3/D4).
 *
 * A command never blocks: it builds one NDJSON line, attaches the current
 * commit point and a fresh op_id, and appends it to the 64-slot queue.  The
 * commit point is the one the caller saw, so a command issued against an
 * outdated view is rejected locally (MF_ERR_STALE) instead of being sent and
 * rejected by the daemon.
 */
#include "mf_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool append(char *buf, size_t cap, size_t *used, const char *fmt, ...) {
    if (*used >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *used) return false;
    *used += (size_t)n;
    return true;
}

MfError mf__require_commit(MfClient *mf, const MfCommitPoint *commit) {
    if (!mf) return MF_ERR_INVALID_ARG;
    if (!mf->tp_open || mf->sync != MF_SYNC_ONLINE)
        return MF_ERR_STALE;
    if (!commit || !mf__commit_equal(commit, &mf->view.commit))
        return MF_ERR_STALE;
    return MF_OK;
}

MfError mf__read_call(MfClient *mf, const char *method, const char *params) {
    if (!mf || !method) return MF_ERR_INVALID_ARG;
    if (!mf->tp_open) return MF_ERR_NOT_CONNECTED;
    MfError rc = mf__enqueue(mf, MF_REQ_CALL, 0, NULL, method,
                             params ? params : "{}");
    if (rc != MF_OK) mf__seterr(mf, rc, "send queue is full");
    return rc;
}

/* Build one command from a complete JSON object body.  The body is copied
 * into a heap buffer so queue.set() can carry thousands of items without an
 * arbitrary 4 KiB stack limit. */
MfError mf__command_kind(MfClient *mf, MfReqKind kind, const char *method,
                         const char *body, size_t body_len, MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !method || !body || body_len < 2 || body[0] != '{' ||
        body[body_len - 1] != '}')
        return MF_ERR_INVALID_ARG;
    if (body_len + 256 > (size_t)MF_REQUEST_MAX) {
        mf__seterr(mf, MF_ERR_OVERLOAD, "command does not fit one frame");
        return MF_ERR_OVERLOAD;
    }
    if (!mf->tp_open) {
        mf__seterr(mf, MF_ERR_NOT_CONNECTED, "not connected");
        return MF_ERR_NOT_CONNECTED;
    }
    if (mf->sync != MF_SYNC_ONLINE) {
        mf__seterr(mf, MF_ERR_STALE, "view is resynchronising");
        return MF_ERR_STALE;
    }
    char op_str[MF_OP_ID_LEN];
    MfOpSlot *slot = mf__op_new(mf, method, op_str, sizeof(op_str));
    if (!slot) {
        mf__seterr(mf, MF_ERR_BUSY, "operation ledger is full");
        return MF_ERR_BUSY;
    }
    size_t inner = body_len - 2;
    size_t tail = 256;
    char *params = malloc(body_len + tail);
    if (!params) {
        slot->used = false;
        return MF_ERR_NOMEM;
    }
    size_t used = 0;
    params[used++] = '{';
    if (inner > 0) {
        memcpy(params + used, body + 1, inner);
        used += inner;
        params[used++] = ',';
    }
    bool ok = append(params, body_len + tail, &used,
                     "\"op_id\":\"%s\",\"session_generation\":{"
                     "\"daemon_instance\":\"%s\",\"library_generation\":%u,"
                     "\"queue_epoch\":%llu}}",
                     op_str, mf->view.commit.daemon_instance,
                     (unsigned)mf->view.commit.library_generation,
                     (unsigned long long)mf->view.commit.queue_epoch);
    if (!ok) {
        free(params);
        slot->used = false;
        mf__seterr(mf, MF_ERR_PROTOCOL, "command params overflow");
        return MF_ERR_PROTOCOL;
    }
    MfError rc = mf__enqueue(mf, kind, slot->id, op_str, method, params);
    free(params);
    if (rc != MF_OK) {
        slot->used = false;
        mf__seterr(mf, rc, "send queue is full");
        return rc;
    }
    if (op_out) *op_out = slot->id;
    return MF_OK;
}

MfError mf__command_dynamic(MfClient *mf, const char *method, char *body,
                            size_t body_len, MfOpId *op_out) {
    return mf__command_kind(mf, MF_REQ_CALL, method, body, body_len, op_out);
}

MfError mf__command(MfClient *mf, const char *method, const char *extra_json,
                    MfOpId *op_out) {
    const char *body = (extra_json && extra_json[0] == '{') ? extra_json : "{}";
    size_t len = strlen(body);
    char *copy = malloc(len + 1);
    if (!copy) return MF_ERR_NOMEM;
    memcpy(copy, body, len + 1);
    MfError rc = mf__command_dynamic(mf, method, copy, len, op_out);
    free(copy);
    return rc;
}

MfError mf_cmd_play(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "playback.play", NULL, op_out);
}
MfError mf_cmd_pause(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "playback.pause", NULL, op_out);
}
MfError mf_cmd_toggle(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "playback.toggle", NULL, op_out);
}
MfError mf_cmd_stop(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "playback.stop", NULL, op_out);
}
MfError mf_cmd_next(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "playback.next", NULL, op_out);
}
MfError mf_cmd_prev(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "playback.prev", NULL, op_out);
}

MfError mf_cmd_seek_ms(MfClient *mf, int64_t position_ms, MfOpId *op_out) {
    if (position_ms < 0) return MF_ERR_INVALID_ARG;
    char extra[64];
    snprintf(extra, sizeof(extra), "{\"position_ms\":%lld}",
             (long long)position_ms);
    return mf__command(mf, "playback.seek", extra, op_out);
}

MfError mf_cmd_set_mode(MfClient *mf, const char *mode, MfOpId *op_out) {
    if (!mode) return MF_ERR_INVALID_ARG;
    if (strcmp(mode, "seq") && strcmp(mode, "shuffle") && strcmp(mode, "one") &&
        strcmp(mode, "pause"))
        return MF_ERR_INVALID_ARG;
    char extra[48];
    snprintf(extra, sizeof(extra), "{\"mode\":\"%s\"}", mode);
    return mf__command(mf, "playback.set_mode", extra, op_out);
}

MfError mf_cmd_set_shuffle(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "queue.set_shuffle", extra, op_out);
}

MfError mf_cmd_set_repeat(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "queue.set_repeat", extra, op_out);
}

MfError mf_cmd_play_track(MfClient *mf, const MfTrackRef *ref, MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !ref) return MF_ERR_INVALID_ARG;
    if (!ref->track_uid[0] || !ref->path[0] || ref->queue_row < 0)
        return MF_ERR_INVALID_ARG;
    MfError rc = mf__require_commit(mf, &ref->commit);
    if (rc != MF_OK) {
        mf__seterr(mf, rc, "track reference commit point is stale");
        return rc;
    }
    char extra[2048];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "track_uid", ref->track_uid);
    json_str(&w, "path", ref->path);
    json_int(&w, "row", ref->queue_row);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "queue.play_index", doc, op_out);
}

bool mf_lib_make_queue_item(const MfClient *mf, int index, MfQueueItem *out) {
    MfTrackInfo info;
    if (!out || !mf_lib_track_at(mf, index, &info)) return false;
    memset(out, 0, sizeof(*out));
    out->library_index = index;
    out->track_uid = info.uid;
    out->path = info.path;
    return true;
}

static int find_track_index(const MfClient *mf, const char *uid, int hint) {
    if (!mf || !mf->lib || !uid || !uid[0]) return -1;
    /* The rendered item usually still points at the same library index.  The
     * O(1) hint keeps a whole-library queue.set linear instead of O(N^2); the
     * linear scan is only the rescan/shrink fallback. */
    if (hint >= 0 && hint < mf->lib->count &&
        !strcmp(mf->lib->tracks[hint].uid, uid))
        return hint;
    for (int i = 0; i < mf->lib->count; i++)
        if (!strcmp(mf->lib->tracks[i].uid, uid)) return i;
    return -1;
}

static MfError queue_set_common(MfClient *mf, const MfCommitPoint *commit,
                                const MfQueueItem *items, int count, int start,
                                bool shuffled, const char *label,
                                const MfQueueOrigin *origin, MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !items || count <= 0) return MF_ERR_INVALID_ARG;
    if (count > MF_MAX_TRACKS) return MF_ERR_OVERLOAD;
    if (!shuffled && (start < 0 || start >= count)) return MF_ERR_INVALID_ARG;
    MfError rc = mf__require_commit(mf, commit);
    if (rc != MF_OK) {
        mf__seterr(mf, rc, "queue commit point is stale");
        return rc;
    }
    if (!mf->lib || mf->lib->count <= 0) {
        mf__seterr(mf, MF_ERR_STALE, "library replica is not ready");
        return MF_ERR_STALE;
    }
    size_t cap = (size_t)count * 80 + 1024;
    char *body = malloc(cap);
    if (!body) return MF_ERR_NOMEM;
    JsonWriter w;
    json_init(&w, body, cap);
    json_obj_open(&w, NULL);
    json_arr_open(&w, "indices");
    for (int i = 0; i < count; i++) {
        if (!items[i].track_uid || !items[i].track_uid[0] ||
            !items[i].path || !items[i].path[0]) {
            free(body);
            return MF_ERR_INVALID_ARG;
        }
        int index = find_track_index(mf, items[i].track_uid,
                                     items[i].library_index);
        if (index < 0 ||
            strcmp(mf->lib->tracks[index].path, items[i].path) != 0) {
            free(body);
            mf__seterr(mf, MF_ERR_STALE, "a queued track left the library");
            return MF_ERR_STALE;
        }
        json_int(&w, NULL, index);
    }
    json_arr_close(&w);
    json_arr_open(&w, "uids");
    for (int i = 0; i < count; i++) {
        if (!items[i].track_uid[0]) {
            free(body);
            return MF_ERR_INVALID_ARG;
        }
        json_str(&w, NULL, items[i].track_uid);
    }
    json_arr_close(&w);
    /* queue.set_shuffled ignores start, but older daemons validate it
     * unconditionally; always send a valid index so a queued shuffle is not
     * rejected asynchronously after the browser has already closed. */
    json_int(&w, "start", shuffled ? 0 : start);
    if (label && label[0]) json_str(&w, "label", label);
    if (origin && origin->kind > 0) {
        json_obj_open(&w, "origin");
        json_int(&w, "kind", origin->kind);
        if (origin->arg[0]) json_str(&w, "arg", origin->arg);
        if (origin->arg2[0]) json_str(&w, "arg2", origin->arg2);
        json_int(&w, "scroll_y", origin->scroll_y);
        json_int(&w, "parent_scroll_y", origin->parent_scroll_y);
        if (origin->trail[0]) json_str(&w, "trail", origin->trail);
        json_int(&w, "focus", origin->focus);
        json_obj_close(&w);
    }
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) {
        free(body);
        return MF_ERR_OVERLOAD;
    }
    size_t len = strlen(doc);
    memmove(body, doc, len + 1);
    MfError rc2 = mf__command_dynamic(
        mf, shuffled ? "queue.set_shuffled" : "queue.set", body, len, op_out);
    free(body);
    return rc2;
}

MfError mf_cmd_queue_set(MfClient *mf, const MfCommitPoint *commit,
                         const MfQueueItem *items, int count, int start,
                         const char *label, MfOpId *op_out) {
    return queue_set_common(mf, commit, items, count, start, false, label,
                            NULL, op_out);
}

MfError mf_cmd_queue_set_shuffled(MfClient *mf, const MfCommitPoint *commit,
                                  const MfQueueItem *items, int count,
                                  const char *label, MfOpId *op_out) {
    return queue_set_common(mf, commit, items, count, 0, true, label, NULL,
                            op_out);
}

MfError mf_cmd_queue_set_origin(MfClient *mf, const MfCommitPoint *commit,
                                const MfQueueItem *items, int count, int start,
                                const char *label, const MfQueueOrigin *origin,
                                MfOpId *op_out) {
    return queue_set_common(mf, commit, items, count, start, false, label,
                            origin, op_out);
}

MfError mf_cmd_queue_set_shuffled_origin(
    MfClient *mf, const MfCommitPoint *commit, const MfQueueItem *items,
    int count, const char *label, const MfQueueOrigin *origin,
    MfOpId *op_out) {
    return queue_set_common(mf, commit, items, count, 0, true, label, origin,
                            op_out);
}

MfError mf_cmd_set_volume(MfClient *mf, int value, MfOpId *op_out) {
    if (value < 0 || value > 120) return MF_ERR_INVALID_ARG;
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"value\":%d}", value);
    return mf__command(mf, "volume.set", extra, op_out);
}

MfError mf_cmd_step_volume(MfClient *mf, int dir, MfOpId *op_out) {
    if (dir != 1 && dir != -1) return MF_ERR_INVALID_ARG;
    char extra[24];
    snprintf(extra, sizeof(extra), "{\"dir\":%d}", dir);
    return mf__command(mf, "volume.step", extra, op_out);
}

MfError mf_cmd_set_loudness(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[24];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "volume.set_loudness", extra, op_out);
}

MfError mf_cmd_library_scan(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "library.scan", NULL, op_out);
}

MfError mf_cmd_library_rebuild(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "library.rebuild", NULL, op_out);
}

MfError mf_cmd_set_dir_ignored(MfClient *mf, const char *path, bool ignored,
                               MfOpId *op_out) {
    if (!path || !path[0]) return MF_ERR_INVALID_ARG;
    char extra[2048];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "path", path);
    json_bool(&w, "on", ignored ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "library.set_dir_ignored", doc, op_out);
}

MfError mf_cmd_playlist_refresh(MfClient *mf, const char *path,
                                MfOpId *op_out) {
    if (!path || !path[0]) return MF_ERR_INVALID_ARG;
    char extra[2048];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "path", path);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "library.playlist_refresh", doc, op_out);
}

MfError mf_cmd_loudness_request(MfClient *mf, const char *path,
                                MfOpId *op_out) {
    if (!path || !path[0]) return MF_ERR_INVALID_ARG;
    char extra[2048];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "path", path);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "loudness.request", doc, op_out);
}

MfError mf_power_set_screen(MfClient *mf, bool on, int wait_ms, MfOpId *op_out) {
    if (wait_ms < 0) wait_ms = 0;
    if (wait_ms > 5000) wait_ms = 5000;
    char extra[64];
    snprintf(extra, sizeof(extra), "{\"on\":%d,\"wait_ms\":%d}", on ? 1 : 0,
             wait_ms);
    return mf__command(mf, "power.set_screen", extra, op_out);
}

MfError mf_cmd_power_set_config(MfClient *mf, const MfPowerConfig *config,
                                MfOpId *op_out) {
    if (!config) return MF_ERR_INVALID_ARG;
    char extra[640];
    snprintf(extra, sizeof(extra),
             "{\"dim_after_s\":%d,\"screen_off_after_s\":%d,"
             "\"screen_off_on_power_s\":%d,\"auto_shutdown_s\":%d,"
             "\"playback_counts_as_activity\":%d,\"auto_suspend\":%d,"
             "\"long_press_ms\":%d,\"perf_mode\":%d,"
             "\"backlight_pct\":%d,\"vis_high_fps\":%d,"
             "\"vis_keep_awake\":%d,\"low_battery_warn_pct\":%d,"
             "\"low_battery_off_pct\":%d,\"low_battery_off_mv\":%d,"
             "\"low_battery_off_delay_s\":%d}",
             config->dim_after_s, config->screen_off_after_s,
             config->screen_off_on_power_s, config->auto_shutdown_s,
             config->playback_counts_as_activity, config->auto_suspend,
             config->long_press_ms, config->perf_mode, config->backlight_pct,
             config->vis_high_fps, config->vis_keep_awake,
             config->low_battery_warn_pct, config->low_battery_off_pct,
             config->low_battery_off_mv, config->low_battery_off_delay_s);
    MfError rc = mf__command(mf, "power.set_config", extra, op_out);
    if (rc == MF_OK) {
        /* Apply optimistically so a settings page reading the view right
         * after set does not bounce the switch back to the old value; the
         * next power.get refresh replaces this with the daemon's echoed
         * config. */
        mf->view.power_config.present = true;
        mf->view.power_config.config = *config;
        mf->view.dirty |= MF_DIRTY_POWER;
    }
    return rc;
}

MfError mf_power_poke(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "power.poke", NULL, op_out);
}

MfError mf_power_dialog_closed(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "power.dialog_closed", NULL, op_out);
}

MfError mf_system_shutdown(MfClient *mf, bool reboot, MfOpId *op_out) {
    char extra[40];
    snprintf(extra, sizeof(extra), "{\"action\":\"%s\"}",
             reboot ? "reboot" : "poweroff");
    return mf__command(mf, "system.shutdown", extra, op_out);
}

MfError mf_system_switch_frontend(MfClient *mf, const char *frontend_path,
                                  MfOpId *op_out) {
    if (!frontend_path || !frontend_path[0]) return MF_ERR_INVALID_ARG;
    char extra[600];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "frontend", frontend_path);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "system.switch_frontend", doc, op_out);
}

MfError mf_cmd_enter_ums(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "system.enter_ums", NULL, op_out);
}
