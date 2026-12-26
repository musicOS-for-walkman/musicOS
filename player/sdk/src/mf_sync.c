/* frontend/src/mf_sync.c - commit points, shadow resync and recovery
 * (ADR-0100 D3).
 *
 * Resync never clears the committed view: the staging copy is parsed behind
 * the scenes, validated against its own session_generation, and only then
 * published in one assignment.  While the swap is in flight
 * view->sync_state == MF_SYNC_RESYNCING so the UI can freeze writes while it
 * keeps rendering the last complete state.
 *
 * The same machinery loads the paginated library replica, the playlist /
 * directory metadata, the settings schema and the peripheral snapshots.  A
 * library page whose generation disagrees with the staged snapshot throws the
 * whole staging replica away and starts over from a fresh snapshot: mixing two
 * index spaces is exactly the bug this phase exists to prevent.
 */
#include "mf_internal.h"

#include <stdio.h>
#include <string.h>

void mf__emit_sync(MfClient *mf, MfSyncState state, MfSyncReason reason) {
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_SYNC_STATE;
    ev.u.sync.state = state;
    ev.u.sync.reason = reason;
    mf__emit(mf, &ev);
}

static void free_staging(MfClient *mf) {
    mf__free_replica(mf->staging_lib);
    mf->staging_lib = NULL;
}

void mf__commit_staged(MfClient *mf) {
    /* Publish the staged snapshot at its exact sequence watermark, then replay
     * any post-snapshot events buffered while pagination was in flight. */
    uint32_t seq = (uint32_t)mf->staging.seq;
    if (mf->staging_lib) {
        int64_t total = mf->staging_lib->total;
        int count = mf->staging_lib->count;
        if (count > mf->staging_lib->capacity)
            count = mf->staging_lib->capacity;
        /* The replica is only publishable when every row the snapshot
         * advertised was actually materialised and fits the fixed array.
         * An oversized/truncated server library must never turn
         * mf_lib_track_at() into an out-of-bounds read. */
        if (total < 0 || total > mf->staging_lib->capacity || count < total) {
            mf__seterr(mf, MF_ERR_PROTOCOL,
                       "library replica is incomplete or oversized");
            free_staging(mf);
            mf->fetch_active = false;
            mf->fetch_stage = MF_FETCH_NONE;
            if (mf->sync == MF_SYNC_RESYNCING) {
                mf->resync_req_pending = false;
                mf->resync_next_ms = mf__now(mf);
            } else {
                mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_PROTOCOL,
                                    "library replica is incomplete");
            }
            return;
        }
        mf->staging_lib->count = count;
    }
    MfLibReplica *old = mf->lib;
    mf->lib = mf->staging_lib;
    mf->staging_lib = NULL;
    if (mf->lib) {
        mf->lib->valid = true;
        mf__replica_finalize(mf->lib);
    }
    mf->view = mf->staging;
    mf->view.seq = seq;
    mf->view.dirty = MF_DIRTY_ALL;
    mf->view.sync_state = MF_SYNC_ONLINE;
    mf->view.commit.local_seq = seq;
    mf->queue_order_count = mf->staging_order_count;
    if (mf->queue_order_count > 0)
        memcpy(mf->queue_order, mf->staging_order,
               sizeof(mf->queue_order[0]) * (size_t)mf->queue_order_count);
    mf->expected_seq = seq + 1;
    mf->max_seen_seq = seq;
    mf->sync = MF_SYNC_ONLINE;
    mf->sync_reason = MF_SYNC_REASON_NONE;
    mf->fetch_active = false;
    mf->fetch_stage = MF_FETCH_NONE;
    mf->resync_req_pending = false;
    mf->refresh_pending = false;
    mf->refresh_cursor = 0;
    mf->refresh_next_ms = mf__now(mf) + MF_REFRESH_INTERVAL_MS;
    mf__seterr(mf, MF_OK, "");

    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_VIEW_COMMITTED;
    ev.seq = seq;
    ev.u.view_committed.dirty = MF_DIRTY_ALL;
    mf__emit(mf, &ev);
    mf__emit_sync(mf, MF_SYNC_ONLINE, MF_SYNC_REASON_NONE);
    /* Free the old replica only after the callback: a handler may still hold
     * the pointer it got from mf_lib_track_at (which copies) but never the
     * replica itself, so this is belt-and-braces for teardown ordering. */
    mf__free_replica(old);
    mf__resync_ev_replay(mf);
}

static MfFetchStage next_stage(MfFetchStage stage) {
    switch (stage) {
    case MF_FETCH_PAGES: return MF_FETCH_DIRS;
    case MF_FETCH_DIRS: return MF_FETCH_PLAYLISTS;
    case MF_FETCH_PLAYLISTS: return MF_FETCH_SETTINGS;
    case MF_FETCH_SETTINGS: return MF_FETCH_ROUTE;
    case MF_FETCH_ROUTE: return MF_FETCH_STORAGE;
    case MF_FETCH_STORAGE: return MF_FETCH_BT;
    case MF_FETCH_BT: return MF_FETCH_WIFI;
    case MF_FETCH_WIFI: return MF_FETCH_AIRPLAY;
    case MF_FETCH_AIRPLAY: return MF_FETCH_WEB;
    case MF_FETCH_WEB: return MF_FETCH_BTSINK;
    case MF_FETCH_BTSINK: return MF_FETCH_USBDAC;
    case MF_FETCH_USBDAC: return MF_FETCH_EQ;
    case MF_FETCH_EQ: return MF_FETCH_DISPLAY;
    case MF_FETCH_DISPLAY: return MF_FETCH_REGION;
    case MF_FETCH_REGION: return MF_FETCH_DONE;
    default: return MF_FETCH_DONE;
    }
}

static bool alloc_staging_replica(MfClient *mf) {
    free_staging(mf);
    int cap = (int)mf->staging.library.tracks;
    if (cap < 0) cap = 0;
    if (cap > MF_MAX_TRACKS) cap = MF_MAX_TRACKS;
    mf->staging_lib = mf__replica_new(cap, &mf->staging.commit);
    if (!mf->staging_lib) return false;
    mf->staging_lib->total = mf->staging.library.tracks;
    mf->staging_lib->visible = mf->staging.library.visible;
    mf->staging_lib->scanning = mf->staging.library.scanning;
    return true;
}

void mf__start_fetch(MfClient *mf, bool initial, uint32_t seq) {
    if (mf->staging.library.tracks > MF_MAX_TRACKS) {
        mf__seterr(mf, MF_ERR_PROTOCOL, "library exceeds MF_MAX_TRACKS");
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_PROTOCOL,
                            "library exceeds MF_MAX_TRACKS");
        return;
    }
    if (!alloc_staging_replica(mf)) {
        free_staging(mf);
        mf->fetch_active = false;
        mf__seterr(mf, MF_ERR_NOMEM, "cannot allocate the library replica");
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_NOMEM,
                            "cannot allocate the library replica");
        return;
    }
    mf->staging.seq = seq;
    mf->staging.dirty = MF_DIRTY_ALL;
    if (!initial) {
        /* Keep the last complete peripheral snapshots if one of the advisory
         * reads fails; the route is already fresh from the snapshot itself. */
        mf->staging.storage = mf->view.storage;
        mf->staging.bt = mf->view.bt;
        mf->staging.wifi = mf->view.wifi;
        mf->staging.airplay = mf->view.airplay;
        mf->staging.web = mf->view.web;
        mf->staging.btsink = mf->view.btsink;
        mf->staging.usbdac = mf->view.usbdac;
        mf->staging.eq = mf->view.eq;
        mf->staging.display = mf->view.display;
        mf->staging.region = mf->view.region;
        mf->staging.settings = mf->view.settings;
    }
    mf->fetch_active = mf->staging_lib != NULL;
    mf__resync_ev_clear(mf);
    mf->fetch_stage = MF_FETCH_PAGES;
    mf->fetch_offset = 0;
    mf->fetch_pending = false;
    mf->fetch_pending_ms = 0;
    mf->fetch_next_ms = mf__now(mf);
    mf->fetch_started_ms = mf->fetch_next_ms;
    mf->fetch_retries = 0;
    mf->resync_req_pending = false;
    mf->sync = initial ? MF_SYNC_SYNCING : MF_SYNC_RESYNCING;
    mf->view.sync_state = mf->sync;
    mf__emit_sync(mf, mf->sync, initial ? MF_SYNC_REASON_LOCAL
                                        : MF_SYNC_REASON_STALE);
}

static bool fetch_enqueue(MfClient *mf, MfReqKind kind, const char *method,
                          const char *params, int aux) {
    MfError rc = mf__enqueue_ex(mf, kind, 0, NULL, method, params, aux, NULL, true);
    if (rc != MF_OK) {
        mf->fetch_next_ms = mf__now(mf) + 100;
        return false;
    }
    mf->fetch_pending = true;
    mf->fetch_pending_ms = mf__now(mf);
    return true;
}

static void fetch_advance(MfClient *mf, uint32_t now) {
    mf->fetch_pending = false;
    mf->fetch_stage = next_stage(mf->fetch_stage);
    mf->fetch_next_ms = now;
    if (mf->fetch_stage == MF_FETCH_DONE) {
        mf__commit_staged(mf);
    }
}

static void fetch_page_failed(MfClient *mf, uint32_t now, const char *why) {
    mf->fetch_pending = false;
    mf->fetch_retries++;
    mf__seterr(mf, MF_ERR_PROTOCOL, why);
    if (mf->fetch_retries > 3) {
        /* Mixed index space: the only safe recovery is a new snapshot. */
        free_staging(mf);
        mf->fetch_active = false;
        mf->fetch_stage = MF_FETCH_NONE;
        mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                         "library page generation changed");
        return;
    }
    mf->fetch_stage = MF_FETCH_PAGES;
    mf->fetch_offset = 0;
    if (!alloc_staging_replica(mf)) {
        mf->fetch_active = false;
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_NOMEM,
                            "cannot allocate the library replica");
        return;
    }
    mf->fetch_next_ms = now;
}

void mf__fetch_tick(MfClient *mf, uint32_t now) {
    if (!mf || !mf->fetch_active || !mf->tp_open) return;
    if ((uint32_t)(now - mf->fetch_started_ms) > MF_RESYNC_BUDGET_MS) {
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_TIMEOUT,
                            "library sync budget exhausted");
        return;
    }
    if (mf->fetch_pending) {
        if ((uint32_t)(now - mf->fetch_pending_ms) <
            MF_FETCH_REQ_TIMEOUT_MS)
            return;
        if (mf->fetch_stage == MF_FETCH_PAGES) {
            fetch_page_failed(mf, now, "library page timed out");
        } else {
            /* A peripheral read is advisory: skip it instead of blocking the
             * whole view commit. */
            fetch_advance(mf, now);
        }
        return;
    }
    if ((int32_t)(now - mf->fetch_next_ms) < 0) return;
    if (!mf->staging_lib) {
        fetch_page_failed(mf, now, "staging replica disappeared");
        return;
    }
    switch (mf->fetch_stage) {
    case MF_FETCH_PAGES: {
        int64_t total = mf->staging_lib->total;
        if (total >= 0 && mf->fetch_offset >= (int)total) {
            fetch_advance(mf, now);
            return;
        }
        char params[64];
        snprintf(params, sizeof(params), "{\"offset\":%d,\"limit\":%d}",
                 mf->fetch_offset, MF_LIB_PAGE);
        (void)fetch_enqueue(mf, MF_REQ_LIB_PAGE, "library.list", params,
                            mf->fetch_offset);
        return;
    }
    case MF_FETCH_DIRS:
        (void)fetch_enqueue(mf, MF_REQ_DIRS, "library.dirs", "{}", 0);
        return;
    case MF_FETCH_PLAYLISTS:
        (void)fetch_enqueue(mf, MF_REQ_PLAYLISTS, "library.playlists", "{}", 0);
        return;
    case MF_FETCH_SETTINGS:
        (void)fetch_enqueue(mf, MF_REQ_SETTINGS, "settings.schema", "{}", 0);
        return;
    case MF_FETCH_ROUTE:
        (void)fetch_enqueue(mf, MF_REQ_ROUTE, "route.get", "{}", 0);
        return;
    case MF_FETCH_STORAGE:
        (void)fetch_enqueue(mf, MF_REQ_STORAGE, "storage.get", "{}", 0);
        return;
    case MF_FETCH_BT:
        (void)fetch_enqueue(mf, MF_REQ_BT, "bt.get", "{}", 0);
        return;
    case MF_FETCH_WIFI:
        (void)fetch_enqueue(mf, MF_REQ_WIFI, "wifi.get", "{}", 0);
        return;
    case MF_FETCH_AIRPLAY:
        (void)fetch_enqueue(mf, MF_REQ_AIRPLAY, "airplay.get", "{}", 0);
        return;
    case MF_FETCH_WEB:
        (void)fetch_enqueue(mf, MF_REQ_WEB, "web.get", "{}", 0);
        return;
    case MF_FETCH_BTSINK:
        (void)fetch_enqueue(mf, MF_REQ_BTSINK, "btsink.get", "{}", 0);
        return;
    case MF_FETCH_USBDAC:
        (void)fetch_enqueue(mf, MF_REQ_USBDAC, "usbdac.get", "{}", 0);
        return;
    case MF_FETCH_EQ:
        (void)fetch_enqueue(mf, MF_REQ_EQ, "eq.get", "{}", 0);
        return;
    case MF_FETCH_DISPLAY:
        (void)fetch_enqueue(mf, MF_REQ_DISPLAY, "display.get", "{}", 0);
        return;
    case MF_FETCH_REGION:
        (void)fetch_enqueue(mf, MF_REQ_REGION, "region.get", "{}", 0);
        return;

    case MF_FETCH_DONE:
    default:
        mf__commit_staged(mf);
        return;
    }
}

void mf__fetch_response(MfClient *mf, MfReqKind kind, int aux,
                        const JsonVal *root, const JsonVal *errv) {
    if (!mf->fetch_active) return;
    uint32_t now = mf__now(mf);
    if (kind == MF_REQ_LIB_PAGE) {
        if (errv) {
            fetch_page_failed(mf, now, "library.list failed");
            return;
        }
        int got = mf__apply_library_page(mf, aux, root, errv);
        if (got < 0 || (got == 0 && aux < (int)mf->staging_lib->total)) {
            fetch_page_failed(mf, now, "library page is inconsistent");
            return;
        }
        mf->fetch_pending = false;
        mf->fetch_offset = aux + got;
        mf->fetch_next_ms = now;
        if (mf->staging_lib->total >= 0 &&
            mf->fetch_offset >= (int)mf->staging_lib->total) {
            mf->fetch_stage = MF_FETCH_DIRS;
            mf->fetch_next_ms = now;
        }
        return;
    }
    if (!errv) {
        switch (kind) {
        case MF_REQ_DIRS:
            mf__apply_dirs(mf, root);
            break;
        case MF_REQ_PLAYLISTS:
            mf__apply_playlists(mf, root);
            break;
        case MF_REQ_SETTINGS:
            mf__apply_settings(mf, root);
            break;
        default:
            mf__apply_domain(mf, kind, root, errv);
            break;
        }
    }
    fetch_advance(mf, now);
}

void mf__enter_resync(MfClient *mf, MfSyncReason reason, const char *why) {
    if (!mf || !mf->tp_open) return;
    if (mf->sync == MF_SYNC_OFFLINE || mf->sync == MF_SYNC_CONNECTING) return;
    if (mf->sync == MF_SYNC_RESYNCING && mf->fetch_active) return;
    /* A generation change or transport restart may move the data-plane
     * rings; drop the old scope mapping and re-open it from the new hello. */
    mf_tap_close(mf->scope_reader);
    mf->scope_reader = NULL;
    mf->sync = MF_SYNC_RESYNCING;
    mf->sync_reason = reason;
    mf->view.sync_state = MF_SYNC_RESYNCING;
    mf->resync_started_ms = mf__now(mf);
    /* Never seed this with 0: the retry check uses a signed 32-bit delta and
     * 0 would look like "far in the future" once CLOCK_MONOTONIC passes
     * 2^31 ms (~24.8 days of uptime). */
    mf->resync_next_ms = mf->resync_started_ms;
    mf->resync_req_pending = false;
    mf->fetch_active = false;
    mf->fetch_stage = MF_FETCH_NONE;
    mf__resync_ev_clear(mf);
    free_staging(mf);
    if (why && why[0])
        mf__seterr(mf, reason == MF_SYNC_REASON_STALE ? MF_ERR_STALE
                                                      : MF_ERR_PROTOCOL,
                   why);
    mf__emit_sync(mf, MF_SYNC_RESYNCING, reason);
}

void mf__resync_tick(MfClient *mf, uint32_t now) {
    if (!mf || mf->sync != MF_SYNC_RESYNCING || !mf->tp_open) return;
    if (mf->fetch_active) {
        mf__fetch_tick(mf, now);
        return;
    }
    if ((uint32_t)(now - mf->resync_started_ms) > MF_RESYNC_BUDGET_MS) {
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_TIMEOUT,
                            "resync budget exhausted");
        return;
    }
    if (mf->resync_req_pending) {
        /* The snapshot request is still unanswered; give it a fresh chance
         * after the interval instead of hanging on one lost frame. */
        if ((int32_t)(now - mf->resync_next_ms) < 0) return;
        mf->resync_req_pending = false;
    }
    if ((int32_t)(now - mf->resync_next_ms) < 0) return;
    MfError rc = mf__enqueue(mf, MF_REQ_SNAPSHOT, 0, NULL, "state.snapshot",
                             "{}");
    if (rc != MF_OK) {
        mf->resync_next_ms = now + 100;
        return;
    }
    mf->resync_req_pending = true;
    mf->resync_next_ms = now + MF_RESYNC_INTERVAL_MS;
}

void mf__drop_connection(MfClient *mf, MfSyncReason reason, MfError code,
                         const char *why) {
    if (!mf) return;
    bool was_open = mf->tp_open;
    mf->tp_open = false;
    mf->hello_done = false;
    mf->sync = MF_SYNC_OFFLINE;
    mf->sync_reason = reason;
    mf->view.sync_state = MF_SYNC_OFFLINE;
    mf->in_len = 0;
    mf->resync_req_pending = false;
    mf->fetch_active = false;
    mf->fetch_stage = MF_FETCH_NONE;
    mf__resync_ev_clear(mf);
    free_staging(mf);
    /* A daemon restart unlinks and recreates the scope SHM under the same
     * path; drop the old mapping now so the next session re-opens it. */
    mf_tap_close(mf->scope_reader);
    mf->scope_reader = NULL;
    mf->refresh_pending = false;
    mf->scope.pending = false;
    mf__free_out_queue(mf);
    mf__clear_requests(mf);
    mf->reconnect_at_ms = mf__now(mf) + MF_RECONNECT_DELAY_MS;
    mf__seterr(mf, code, why);
    if (was_open) {
        MfEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.kind = MF_EV_CONNECTION;
        ev.seq = mf->view.seq;
        ev.u.connection.connected = false;
        mf__emit(mf, &ev);
        mf__emit_sync(mf, MF_SYNC_OFFLINE, reason);
    }
    mf__op_on_disconnect(mf, why);
}

/* Reopen the transport and start a fresh handshake.  Shared by the automatic
 * policy (mf__maybe_reconnect) and the explicit mf_reconnect(), which must
 * work even when auto_reconnect is disabled. */
MfError mf__reconnect_now(MfClient *mf) {
    if (!mf || !mf->tp.reopen) return MF_ERR_UNSUPPORTED;
    if (mf->tp_open) return MF_OK;
    uint32_t now = mf__now(mf);
    if (mf->tp.reopen(mf->tp.ctx) != 0) {
        mf->reconnect_at_ms = now + MF_RECONNECT_DELAY_MS;
        mf__seterr(mf, MF_ERR_IO, "transport reopen failed");
        return MF_ERR_IO;
    }
    mf->tp_open = true;
    mf__begin_session(mf);
    mf->view.sync_state = MF_SYNC_CONNECTING;
    mf->last_rx_ms = now;
    MfError rc = mf__start_handshake(mf);
    if (rc != MF_OK) {
        mf->tp_open = false;
        mf->reconnect_at_ms = now + MF_RECONNECT_DELAY_MS;
        return rc;
    }
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_CONNECTION;
    ev.seq = mf->view.seq;
    ev.u.connection.connected = true;
    mf__emit(mf, &ev);
    mf->sync_reason = MF_SYNC_REASON_RECONNECT;
    mf__emit_sync(mf, MF_SYNC_CONNECTING, MF_SYNC_REASON_RECONNECT);
    return MF_OK;
}

void mf__maybe_reconnect(MfClient *mf, uint32_t now) {
    if (!mf || mf->tp_open) return;
    if (!mf->cfg.auto_reconnect || !mf->tp.reopen) return;
    if (mf->reconnect_at_ms &&
        (int32_t)(now - mf->reconnect_at_ms) < 0)
        return;
    (void)mf__reconnect_now(mf);
}

/* ---- throttled peripheral refresh ------------------------------------ */

MfError mf__enqueue_read_kind(MfClient *mf, MfReqKind kind, int aux,
                              const char *method, const char *params) {
    if (!mf || !method) return MF_ERR_INVALID_ARG;
    if (!mf->tp_open) return MF_ERR_NOT_CONNECTED;
    return mf__enqueue_ex(mf, kind, 0, NULL, method, params, aux, NULL, false);
}

static void refresh_issue(MfClient *mf, uint32_t now) {
    int target = mf->refresh_cursor % MF_REFRESH_COUNT;
    mf->refresh_cursor = (target + 1) % MF_REFRESH_COUNT;
    MfError rc = MF_ERR_UNSUPPORTED;
    switch (target) {
    case MF_REFRESH_LIBRARY:
        rc = mf__enqueue_read_kind(mf, MF_REQ_LIB_SUMMARY, 0, "library.list",
                                   "{\"offset\":0,\"limit\":1}");
        break;
    case MF_REFRESH_ROUTE:
        rc = mf__enqueue_read_kind(mf, MF_REQ_ROUTE, 0, "route.get", "{}");
        break;
    case MF_REFRESH_STORAGE:
        rc = mf__enqueue_read_kind(mf, MF_REQ_STORAGE, 0, "storage.get", "{}");
        break;
    case MF_REFRESH_BT:
        rc = mf__enqueue_read_kind(mf, MF_REQ_BT, 0, "bt.get", "{}");
        break;
    case MF_REFRESH_WIFI:
        rc = mf__enqueue_read_kind(mf, MF_REQ_WIFI, 0, "wifi.get", "{}");
        break;
    case MF_REFRESH_AIRPLAY:
        rc = mf__enqueue_read_kind(mf, MF_REQ_AIRPLAY, 0, "airplay.get", "{}");
        break;
    case MF_REFRESH_WEB:
        rc = mf__enqueue_read_kind(mf, MF_REQ_WEB, 0, "web.get", "{}");
        break;
    case MF_REFRESH_BTSINK:
        rc = mf__enqueue_read_kind(mf, MF_REQ_BTSINK, 0, "btsink.get", "{}");
        break;
    case MF_REFRESH_USBDAC:
        rc = mf__enqueue_read_kind(mf, MF_REQ_USBDAC, 0, "usbdac.get", "{}");
        break;
    case MF_REFRESH_EQ:
        rc = mf__enqueue_read_kind(mf, MF_REQ_EQ, 0, "eq.get", "{}");
        break;
    case MF_REFRESH_DISPLAY:
        rc = mf__enqueue_read_kind(mf, MF_REQ_DISPLAY, 0, "display.get", "{}");
        break;
    case MF_REFRESH_REGION:
        rc = mf__enqueue_read_kind(mf, MF_REQ_REGION, 0, "region.get", "{}");
        break;
    case MF_REFRESH_SETTINGS:
        rc = mf__enqueue_read_kind(mf, MF_REQ_SETTINGS, 0, "settings.schema",
                                   "{}");
        break;
    case MF_REFRESH_POWER:
        rc = mf__enqueue_read_kind(mf, MF_REQ_POWER_CONFIG, 0, "power.get",
                                   "{}");
        break;
    default:
        break;
    }
    mf->refresh_next_ms = now + MF_REFRESH_INTERVAL_MS;
    if (rc == MF_OK) {
        mf->refresh_pending = true;
        mf->refresh_pending_ms = now;
    }
}

void mf__refresh_tick(MfClient *mf, uint32_t now) {
    if (!mf || mf->sync != MF_SYNC_ONLINE || mf->fetch_active) return;
    if (mf->refresh_pending) {
        if ((uint32_t)(now - mf->refresh_pending_ms) <
            MF_FETCH_REQ_TIMEOUT_MS)
            return;
        mf->refresh_pending = false;
    }
    if ((int32_t)(now - mf->refresh_next_ms) < 0) return;
    refresh_issue(mf, now);
}

void mf__request_refresh(MfClient *mf, MfRefreshTarget target) {
    if (!mf || mf->sync != MF_SYNC_ONLINE) return;
    mf->refresh_cursor = (int)target % MF_REFRESH_COUNT;
    mf->refresh_next_ms = mf__now(mf);
}
