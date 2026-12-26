/* frontend/src/mf_view.c - snapshot parsing, event application and the
 * read-only view projection (ADR-0100 D3/D4).
 *
 * Both the hello payload and state.snapshot are parsed here, so a cold start
 * and a resync cannot describe the same daemon state differently.  The queue
 * object carries its own generation/epoch; rejecting a document where those
 * disagree with session_generation is the local "same generation" check.
 *
 * Peripherals are parsed from their own read methods into the same view (or
 * into the staging view while a fetch is in flight).  Nothing here allocates
 * per event except the shadow replica, which is owned by mf_sync.c.
 */
#include "mf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int32_t json_i32(const JsonVal *obj, const char *key, int32_t dflt) {
    return (int32_t)json_int_or(json_get(obj, key), dflt);
}

static int64_t json_i64(const JsonVal *obj, const char *key, int64_t dflt) {
    return (int64_t)json_int_or(json_get(obj, key), dflt);
}

static bool json_boolv(const JsonVal *obj, const char *key, bool dflt) {
    const JsonVal *v = json_get(obj, key);
    if (!v) return dflt;
    if (v->type == JSON_BOOL) return v->bval != 0;
    if (v->type == JSON_NUM) return v->num != 0;
    return dflt;
}

bool mf__json_str(const JsonVal *v, char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = 0;
    return json_str_to(v, out, cap) == 1;
}

void mf__view_defaults(MfView *v) {
    if (!v) return;
    memset(v, 0, sizeof(*v));
    v->playback.song = -1;
    v->playback.mode = MF_MODE_SEQ;
    v->power.battery_capacity = -1;
    v->power.battery_mv = -1;
    v->power.screen_on = true;
    v->sync_state = MF_SYNC_OFFLINE;
    v->settings.present = false;
    v->eq.band_count = MF_EQ_BANDS;
}

bool mf__parse_commit_json(const JsonVal *sg, MfCommitPoint *out) {
    if (!sg || sg->type != JSON_OBJ || !out) return false;
    char id[MF_MAX_DAEMON_INSTANCE];
    if (!mf__json_str(json_get(sg, "daemon_instance"), id, sizeof(id)) ||
        !id[0])
        return false;
    long long lib = json_int_or(json_get(sg, "library_generation"), -1);
    long long qe = json_int_or(json_get(sg, "queue_epoch"), -1);
    if (lib < 0 || qe < 0) return false;
    memset(out, 0, sizeof(*out));
    snprintf(out->daemon_instance, sizeof(out->daemon_instance), "%s", id);
    out->library_generation = (uint32_t)lib;
    out->queue_epoch = (uint64_t)qe;
    return true;
}

bool mf__commit_equal(const MfCommitPoint *a, const MfCommitPoint *b) {
    if (!a || !b) return false;
    return !strcmp(a->daemon_instance, b->daemon_instance) &&
           a->library_generation == b->library_generation &&
           a->queue_epoch == b->queue_epoch;
}

static void parse_playback(const JsonVal *obj, MfPlaybackView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->song = json_i32(obj, "song", out->song);
    mf__json_str(json_get(obj, "title"), out->title, sizeof(out->title));
    mf__json_str(json_get(obj, "artist"), out->artist, sizeof(out->artist));
    mf__json_str(json_get(obj, "album"), out->album, sizeof(out->album));
    mf__json_str(json_get(obj, "path"), out->path, sizeof(out->path));
    char state[24] = "";
    mf__json_str(json_get(obj, "state"), state, sizeof(state));
    out->playing = !strcmp(state, "playing");
    char mode[24] = "";
    mf__json_str(json_get(obj, "mode"), mode, sizeof(mode));
    if (!strcmp(mode, "pause")) out->mode = MF_MODE_PAUSE;
    else if (!strcmp(mode, "shuffle")) out->mode = MF_MODE_SHUFFLE;
    else if (!strcmp(mode, "one")) out->mode = MF_MODE_ONE;
    else if (!strcmp(mode, "seq")) out->mode = MF_MODE_SEQ;
    out->seeking = json_boolv(obj, "seeking", out->seeking);
    out->position_ms = json_i64(obj, "elapsed_ms", out->position_ms);
    out->duration_ms = json_i64(obj, "duration_ms", out->duration_ms);
}

static void parse_queue(const JsonVal *obj, MfQueueView *out, int *order,
                        int *order_count, int order_cap) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->count = json_i32(obj, "count", out->count);
    out->pos = json_i32(obj, "pos", out->pos);
    out->custom = json_i32(obj, "custom", out->custom);
    out->generation = (uint32_t)json_i64(obj, "generation", out->generation);
    out->epoch = (uint64_t)json_i64(obj, "epoch", (int64_t)out->epoch);
    out->shuffled = json_boolv(obj, "shuffled", out->shuffled);
    mf__json_str(json_get(obj, "label"), out->label, sizeof(out->label));
    const JsonVal *rows = json_get(obj, "order");
    if (rows && rows->type == JSON_ARR && order) {
        int n = 0;
        for (const JsonVal *v = rows->child; v && n < order_cap; v = v->next) {
            if (v->type != JSON_NUM) continue;
            order[n++] = (int)v->num;
        }
        *order_count = n;
    }
}

static void parse_volume(const JsonVal *obj, MfVolumeView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->value = json_i32(obj, "value", out->value);
    out->loudness = json_boolv(obj, "loudness", out->loudness);
    out->mix_active = json_boolv(obj, "mix_active", out->mix_active);
}

static void parse_library(const JsonVal *obj, MfLibrarySummaryView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->tracks = json_i64(obj, "tracks", out->tracks);
    out->visible = json_i64(obj, "visible", out->visible);
    out->scanning = json_boolv(obj, "scanning", out->scanning);
    out->scan_done = json_i32(obj, "scan_done", out->scan_done);
    out->scan_total = json_i32(obj, "scan_total", out->scan_total);
}

static void parse_power(const JsonVal *obj, MfPowerView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    mf__json_str(json_get(obj, "state"), out->state, sizeof(out->state));
    out->backlight = json_i32(obj, "backlight", out->backlight);
    out->screen_on = strcmp(out->state, "off") != 0;
    /* The snapshot carries the gauge so a cold frontend does not have to wait
     * for the next power.battery event to draw the status bar. */
    out->battery_capacity = json_i32(obj, "battery_capacity",
                                     out->battery_capacity);
    out->charging = json_i32(obj, "battery_charging",
                             out->charging ? 1 : 0) != 0;
    out->battery_mv = json_i32(obj, "battery_mv", out->battery_mv);
}

bool mf__parse_view(MfClient *mf, const JsonVal *root, MfView *out) {
    if (!root || root->type != JSON_OBJ || !out) return false;
    mf__view_defaults(out);
    if (json_int_or(json_get(root, "protocol_version"), -1) != MF_PROTOCOL_VERSION)
        return false;
    MfCommitPoint cp;
    if (!mf__parse_commit_json(json_get(root, "session_generation"), &cp))
        return false;
    out->commit = cp;
    out->seq = (uint64_t)json_int_or(json_get(root, "seq"), 0);
    out->sync_state = MF_SYNC_ONLINE;

    parse_playback(json_get(root, "playback"), &out->playback);
    const JsonVal *queue = json_get(root, "queue");
    if (queue && queue->type == JSON_OBJ) {
        bool staging = mf && out == &mf->staging;
        parse_queue(queue, &out->queue,
                    staging ? mf->staging_order : NULL,
                    staging ? &mf->staging_order_count : NULL,
                    staging ? MF_MAX_TRACKS : 0);
        long long gen = json_int_or(json_get(queue, "generation"), -1);
        long long epoch = json_int_or(json_get(queue, "epoch"), -1);
        /* The queue object and session_generation are produced from the same
         * PlayerCore; a mismatch means the daemon state moved between the two
         * writes and this document must not be published. */
        if (gen >= 0 && (uint32_t)gen != cp.library_generation) return false;
        if (epoch >= 0 && (uint64_t)epoch != cp.queue_epoch) return false;
    }
    parse_volume(json_get(root, "volume"), &out->volume);
    parse_library(json_get(root, "library"), &out->library);
    parse_power(json_get(root, "power"), &out->power);
    mf__parse_route(json_get(root, "route"), &out->route);
    return true;
}

/* ---- library replica (allocation/finalisation live in mf_library.c) --- */

static void parse_track(const JsonVal *row, MfTrackInfo *t) {
    memset(t, 0, sizeof(*t));
    t->id = json_i32(row, "id", 0);
    mf__json_str(json_get(row, "uid"), t->uid, sizeof(t->uid));
    mf__json_str(json_get(row, "path"), t->path, sizeof(t->path));
    mf__json_str(json_get(row, "cover"), t->cover, sizeof(t->cover));
    mf__json_str(json_get(row, "title"), t->title, sizeof(t->title));
    mf__json_str(json_get(row, "artist"), t->artist, sizeof(t->artist));
    mf__json_str(json_get(row, "album"), t->album, sizeof(t->album));
    mf__json_str(json_get(row, "album_artist"), t->album_artist,
                 sizeof(t->album_artist));
    mf__json_str(json_get(row, "codec"), t->codec, sizeof(t->codec));
    mf__json_str(json_get(row, "format"), t->format, sizeof(t->format));
    t->track_no = json_i32(row, "track_no", 0);
    t->disc_no = json_i32(row, "disc_no", 0);
    t->duration_ms = (int64_t)json_i32(row, "duration", 0) * 1000;
    t->file_size = json_i64(row, "file_size", 0);
    t->sample_rate = json_i32(row, "sample_rate", 0);
    t->channels = json_i32(row, "channels", 0);
    t->bit_depth = json_i32(row, "bit_depth", 0);
    t->ignored = json_boolv(row, "ignored", false);
    const JsonVal *artists = json_get(row, "artists");
    int n = 0;
    if (artists && artists->type == JSON_ARR) {
        for (const JsonVal *a = artists->child;
             a && n < MF_MAX_TRACK_ARTISTS; a = a->next) {
            if (!mf__json_str(a, t->artists[n], sizeof(t->artists[n])))
                continue;
            n++;
        }
    }
    t->artist_count = json_i32(row, "artist_count", n);
    if (t->artist_count > n) t->artist_count = n;
    if (t->artist_count < 0) t->artist_count = 0;
}

int mf__apply_library_page(MfClient *mf, int offset, const JsonVal *root,
                           const JsonVal *errv) {
    (void)errv;
    if (!root || root->type != JSON_OBJ || !mf->staging_lib) return -1;
    MfLibReplica *r = mf->staging_lib;
    char inst[MF_MAX_DAEMON_INSTANCE] = "";
    mf__json_str(json_get(root, "daemon_instance"), inst, sizeof(inst));
    long long gen = json_int_or(json_get(root, "generation"), -1);
    long long total = json_int_or(json_get(root, "total"), -1);
    long long page_off = json_int_or(json_get(root, "offset"), -1);
    if (strcmp(inst, r->commit.daemon_instance) != 0 ||
        gen < 0 || (uint32_t)gen != r->commit.library_generation ||
        total < 0 || total > r->capacity || page_off != offset) {
        r->valid = false;
        return -1;
    }
    r->total = total;
    r->visible = json_i64(root, "visible", r->visible);
    r->scanning = json_boolv(root, "scanning", r->scanning);
    const JsonVal *rows = json_get(root, "rows");
    int got = 0;
    if (rows && rows->type == JSON_ARR) {
        for (const JsonVal *row = rows->child; row; row = row->next) {
            int index = json_i32(row, "index", -1);
            /* library.list is ordered: a gap or a duplicate would leave a
             * hole in the replica, so reject the whole page. */
            if (index != offset + got || index >= r->capacity) {
                r->valid = false;
                return -1;
            }
            parse_track(row, &r->tracks[index]);
            if (index >= r->count) r->count = index + 1;
            got++;
        }
    }
    if (offset + got > r->total) {
        r->valid = false;
        return -1;
    }
    r->valid = true;
    return got;
}

void mf__apply_dirs(MfClient *mf, const JsonVal *root) {
    if (!root || root->type != JSON_OBJ || !mf->staging_lib) return;
    MfLibReplica *r = mf->staging_lib;
    const JsonVal *arr = json_get(root, "ignored");
    int n = 0;
    if (arr && arr->type == JSON_ARR) {
        for (const JsonVal *v = arr->child;
             v && n < MF_MAX_IGNORED_DIRS; v = v->next) {
            if (!mf__json_str(v, r->ignored[n], sizeof(r->ignored[n])))
                continue;
            n++;
        }
    }
    r->ignored_count = n;
}

void mf__apply_playlists(MfClient *mf, const JsonVal *root) {
    if (!root || root->type != JSON_OBJ || !mf->staging_lib) return;
    MfLibReplica *r = mf->staging_lib;
    const JsonVal *arr = json_get(root, "items");
    int n = 0;
    if (arr && arr->type == JSON_ARR) {
        for (const JsonVal *it = arr->child;
             it && n < MF_MAX_PLAYLISTS; it = it->next) {
            MfPlaylistInfo *p = &r->playlists[n];
            memset(p, 0, sizeof(*p));
            p->id = json_i32(it, "id", 0);
            mf__json_str(json_get(it, "path"), p->path, sizeof(p->path));
            mf__json_str(json_get(it, "name"), p->name, sizeof(p->name));
            p->track_count = json_i32(it, "track_count", 0);
            n++;
        }
    }
    r->playlist_count = n;
}


static MfVolumeSource volume_source(const char *name) {
    if (!name) return MF_VOLUME_SOURCE_UNKNOWN;
    if (!strcmp(name, "key")) return MF_VOLUME_SOURCE_KEY;
    if (!strcmp(name, "avrcp")) return MF_VOLUME_SOURCE_AVRCP;
    if (!strcmp(name, "client")) return MF_VOLUME_SOURCE_CLIENT;
    return MF_VOLUME_SOURCE_UNKNOWN;
}

static void emit_playback(MfClient *mf, uint32_t seq) {
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_PLAYBACK_STATE;
    ev.seq = seq;
    ev.u.playback.playback = mf->view.playback;
    mf__emit(mf, &ev);
}

static void apply_commit(MfClient *mf, const JsonVal *root, uint32_t seq) {
    MfCommitPoint cp;
    if (!mf__parse_commit_json(json_get(root, "session_generation"), &cp))
        return;
    cp.local_seq = seq;
    mf->view.commit = cp;
}

void mf__apply_event(MfClient *mf, const JsonVal *root, const char *name,
                     bool emit_control) {
    const JsonVal *data = json_get(root, "data");
    uint32_t seq = (uint32_t)json_int_or(json_get(root, "seq"), 0);
    MfEvent ev;

    /* Publish the event's watermark BEFORE any user callback can run: an
     * on_event handler is allowed to submit mf_cmd_* immediately, and those
     * must be stamped with this event's commit point, not the previous one. */
    apply_commit(mf, root, seq);
    mf->view.seq = seq;

    if (!strcmp(name, "playback.state")) {
        /* core_write_playback() emits `{"playback":{...}}`; accept a flat
         * object too so a future daemon simplification stays compatible. */
        const JsonVal *pb = json_get(data, "playback");
        parse_playback(pb ? pb : data, &mf->view.playback);
        mf->view.dirty |= MF_DIRTY_PLAYBACK;
        emit_playback(mf, seq);
    } else if (!strcmp(name, "playback.position")) {
        mf->view.playback.position_ms =
            json_i64(data, "position_ms", mf->view.playback.position_ms);
        mf->view.playback.duration_ms =
            json_i64(data, "duration_ms", mf->view.playback.duration_ms);
        mf->view.dirty |= MF_DIRTY_PLAYBACK;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_POSITION;
        ev.seq = seq;
        ev.u.position.position_ms = mf->view.playback.position_ms;
        ev.u.position.duration_ms = mf->view.playback.duration_ms;
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "queue.changed")) {
        const JsonVal *q = json_get(data, "queue");
        parse_queue(q ? q : data, &mf->view.queue, mf->queue_order,
                    &mf->queue_order_count, MF_MAX_TRACKS);
        mf->view.dirty |= MF_DIRTY_QUEUE;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_QUEUE_CHANGED;
        ev.seq = seq;
        ev.u.queue.queue = mf->view.queue;
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "volume.changed")) {
        mf->view.volume.value =
            json_i32(data, "value", mf->view.volume.value);
        mf->view.volume.loudness =
            json_boolv(data, "loudness", mf->view.volume.loudness);
        mf->view.dirty |= MF_DIRTY_VOLUME;
        char srcname[16] = "";
        mf__json_str(json_get(data, "source"), srcname, sizeof(srcname));
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_VOLUME_CHANGED;
        ev.seq = seq;
        ev.u.volume.value = mf->view.volume.value;
        ev.u.volume.source = volume_source(srcname);
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.state")) {
        mf__json_str(json_get(data, "state"), mf->view.power.state,
                     sizeof(mf->view.power.state));
        mf->view.power.present = true;
        mf->view.power.screen_on = strcmp(mf->view.power.state, "off") != 0;
        mf->view.dirty |= MF_DIRTY_POWER;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_POWER_STATE;
        ev.seq = seq;
        ev.u.power.power = mf->view.power;
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.wake")) {
        mf->view.power.present = true;
        mf->view.power.screen_on = true;
        snprintf(mf->view.power.state, sizeof(mf->view.power.state), "%s",
                 "active");
        mf->view.dirty |= MF_DIRTY_POWER;
        if (emit_control) {
            memset(&ev, 0, sizeof(ev));
            ev.kind = MF_EV_POWER_WAKE;
            ev.seq = seq;
            ev.u.wake.resume = json_boolv(data, "resume", false);
            mf__emit(mf, &ev);
        }
    } else if (!strcmp(name, "power.screen_off") ||
               !strcmp(name, "power.screen_on")) {
        bool on = !strcmp(name, "power.screen_on");
        mf->view.power.present = true;
        mf->view.power.screen_on = on;
        snprintf(mf->view.power.state, sizeof(mf->view.power.state), "%s",
                 on ? "active" : "off");
        mf->view.dirty |= MF_DIRTY_POWER;
        if (emit_control) {
            memset(&ev, 0, sizeof(ev));
            ev.kind = MF_EV_SCREEN_TRANSITION;
            ev.seq = seq;
            ev.u.screen.on = on;
            ev.u.screen.resume = false;
            ev.u.screen.ack_id =
                (uint32_t)json_int_or(json_get(data, "ack_id"), 0);
            ev.u.screen.timeout_ms = json_i32(data, "timeout_ms", 500);
            snprintf(ev.u.screen.name, sizeof(ev.u.screen.name), "%s", name);
            mf__emit(mf, &ev);
        }
    } else if (!strcmp(name, "power.suspend_resume")) {
        mf->view.power.present = true;
        mf->view.power.suspend_pending = true;
        mf->view.dirty |= MF_DIRTY_POWER;
        if (emit_control) {
            memset(&ev, 0, sizeof(ev));
            ev.kind = MF_EV_SUSPEND_RESUME;
            ev.seq = seq;
            ev.u.suspend.ack_id =
                (uint32_t)json_int_or(json_get(data, "ack_id"), 0);
            ev.u.suspend.name[0] = 0;
            snprintf(ev.u.suspend.name, sizeof(ev.u.suspend.name), "%s", name);
            mf__emit(mf, &ev);
        }
    } else if (!strcmp(name, "power.screen_applied")) {
        mf->view.power.suspend_pending = false;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_SCREEN_APPLIED;
        ev.seq = seq;
        mf__json_str(json_get(data, "event"), ev.u.screen_applied.event,
                     sizeof(ev.u.screen_applied.event));
        ev.u.screen_applied.ack_id =
            (uint32_t)json_int_or(json_get(data, "ack_id"), 0);
        ev.u.screen_applied.acked = json_boolv(data, "acked", false);
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.dialog") ||
               !strcmp(name, "power.dialog_close")) {
        if (emit_control) {
            memset(&ev, 0, sizeof(ev));
            ev.kind = MF_EV_POWER_DIALOG;
            ev.seq = seq;
            ev.u.dialog.open = !strcmp(name, "power.dialog");
            mf__emit(mf, &ev);
        }
    } else if (!strcmp(name, "power.battery")) {
        mf->view.power.present = true;
        mf->view.power.battery_capacity =
            json_i32(data, "capacity", mf->view.power.battery_capacity);
        mf->view.power.battery_mv =
            json_i32(data, "voltage_mv", mf->view.power.battery_mv);
        mf->view.power.charging =
            json_boolv(data, "charging", mf->view.power.charging);
        mf->view.dirty |= MF_DIRTY_POWER;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_BATTERY;
        ev.seq = seq;
        ev.u.battery.present = true;
        ev.u.battery.capacity = mf->view.power.battery_capacity;
        ev.u.battery.voltage_mv = mf->view.power.battery_mv;
        ev.u.battery.charging = mf->view.power.charging;
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "toast")) {
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_TOAST;
        ev.seq = seq;
        mf__json_str(json_get(data, "message"), ev.u.toast.text,
                     sizeof(ev.u.toast.text));
        char level[16] = "";
        mf__json_str(json_get(data, "level"), level, sizeof(level));
        ev.u.toast.level = !strcmp(level, "error") ? 2
                           : !strcmp(level, "warn") ? 1 : 0;
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "op.finished")) {
        char op_id[MF_OP_ID_LEN] = "";
        char state[16] = "";
        mf__json_str(json_get(data, "op_id"), op_id, sizeof(op_id));
        mf__json_str(json_get(data, "state"), state, sizeof(state));
        MfOpSlot *slot = mf__op_find_str(mf, op_id);
        if (slot && slot->state == MF_OP_PENDING) {
            if (!strcmp(state, "ok"))
                mf__op_set(mf, slot, MF_OP_APPLIED, MF_OK, NULL, NULL);
            else if (!strcmp(state, "pending"))
                slot->poll_armed = true;
            else {
                char emsg[MF_MAX_MESSAGE] = "";
                mf__json_str(json_get(data, "message"), emsg, sizeof(emsg));
                mf__op_set(mf, slot, MF_OP_REJECTED, MF_ERR_IO, "IO_ERROR",
                           emsg[0] ? emsg : "asynchronous job failed");
            }
        }
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_OP_FINISHED;
        ev.seq = seq;
        snprintf(ev.u.op_finished.op_id, sizeof(ev.u.op_finished.op_id), "%s",
                 op_id);
        ev.u.op_finished.ok = !strcmp(state, "ok");
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "artwork.ready")) {
        /* The daemon's push names the *source* path, not the cache file.  Turn
         * it into the cache answer the UI can upload, so MF_EV_ARTWORK_READY
         * always carries a readable `.argb` path on success. */
        char src[MF_MAX_PATH] = "";
        int side = json_i32(data, "side", 0);
        mf__json_str(json_get(data, "path"), src, sizeof(src));
        if (src[0])
            (void)mf_artwork_resolve(mf, src, side > 0 ? side : 448, false);
    } else if (!strcmp(name, "library.changed")) {
        parse_library(data, &mf->view.library);
        mf->view.dirty |= MF_DIRTY_LIBRARY;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_LIBRARY_CHANGED;
        ev.seq = seq;
        ev.u.library.library = mf->view.library;
        mf__emit(mf, &ev);
        long long gen = json_int_or(json_get(data, "generation"), -1);
        /* Compare against the replica: apply_commit() already advanced view.commit. */
        if (gen >= 0 && (!mf->lib || (uint32_t)gen != mf->lib->commit.library_generation))
            mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP, "library generation changed");
    } else if (!strcmp(name, "bt.changed")) {
        mf->view.bt.present = true;
        mf->view.bt.powered = json_boolv(data, "on", mf->view.bt.powered);
        mf->view.dirty |= MF_DIRTY_BT;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_BT_CHANGED;
        ev.seq = seq;
        ev.u.bt.bt = mf->view.bt;
        mf__emit(mf, &ev);
        /* The pushed payload is only the status-bar summary; refresh the full
         * adapter/device snapshot once the tick can fit another request. */
        mf__request_refresh(mf, MF_REFRESH_BT);
    } else if (!strcmp(name, "wifi.changed")) {
        mf->view.wifi.present = true;
        mf->view.wifi.powered = json_boolv(data, "powered", mf->view.wifi.powered);
        mf->view.wifi.connected = json_boolv(data, "connected", mf->view.wifi.connected);
        mf->view.wifi.ssh_running = json_boolv(data, "ssh_running", mf->view.wifi.ssh_running);
        mf->view.wifi.rssi = json_i32(data, "rssi", mf->view.wifi.rssi);
        mf__json_str(json_get(data, "state"), mf->view.wifi.state, sizeof(mf->view.wifi.state));
        mf__json_str(json_get(data, "ssid"), mf->view.wifi.ssid, sizeof(mf->view.wifi.ssid));
        mf__json_str(json_get(data, "ip"), mf->view.wifi.ip, sizeof(mf->view.wifi.ip));
        mf->view.dirty |= MF_DIRTY_WIFI;
        mf__emit_ext(mf, MF_EXT_WIFI, MF_DIRTY_WIFI);
        mf__request_refresh(mf, MF_REFRESH_WIFI);
    } else if (!strcmp(name, "airplay.changed")) {
        mf__apply_airplay_event(mf, data);
    } else if (!strcmp(name, "web.changed")) {
        mf__apply_web_event(mf, data);
    } else if (!strcmp(name, "web.confirm")) {
        mf__apply_web_confirm_event(mf, seq, data);
    } else if (!strcmp(name, "eq.changed")) {
        mf__parse_eq(data, &mf->view.eq);
        mf->view.dirty |= MF_DIRTY_EQ;
        mf__emit_ext(mf, MF_EXT_EQ, MF_DIRTY_EQ);
    }
    /* Unknown events (state.heartbeat, power.wake, ...) still refreshed the
     * watermark at the top; their payload is simply not projected yet. */
}

void mf__apply_playlist_tracks(MfClient *mf, const char *path,
                               const JsonVal *root, const JsonVal *errv) {
    if (!mf || !path) return;
    if (strcmp(path, mf->playlist_path) != 0) return;   /* stale answer */
    mf->playlist_ready = false;
    mf->playlist_id_count = 0;
    if (errv || !root || root->type != JSON_OBJ) return;
    const JsonVal *ids = json_get(root, "ids");
    int n = 0;
    if (ids && ids->type == JSON_ARR) {
        for (const JsonVal *v = ids->child; v && n < MF_MAX_TRACKS;
             v = v->next) {
            if (v->type != JSON_NUM) continue;
            mf->playlist_ids[n++] = (int)v->num;
        }
    }
    mf->playlist_id_count = n;
    mf->playlist_ready = true;
    mf->view.dirty |= MF_DIRTY_LIBRARY;
    mf__emit_ext(mf, MF_EXT_LIBRARY, MF_DIRTY_LIBRARY);
}

const MfView *mf_view(const MfClient *mf) {
    return mf ? &mf->view : NULL;
}
