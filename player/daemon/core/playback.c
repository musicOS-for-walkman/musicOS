/* core/playback.c - see core/playback.h.
 *
 * Moved verbatim out of ui/ui_playback.c (ADR-0098 Phase 1); the widget calls
 * it used to make are now `hooks.changed()` bitmask notifications.
 */
#define _GNU_SOURCE
#include "daemon/core/playback.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/mix.h"
#include "daemon/core/queue.h"
#include "daemon/core/session.h"
#include "daemon/library/library.h"
#include "shared/log.h"
#include "web_media.h"

static void notify(PlayerCore *core, unsigned dirty) {
    if (core && core->hooks.changed) core->hooks.changed(core->hooks.ctx, dirty);
}

static void toast(PlayerCore *core, const char *text) {
    if (core && core->hooks.toast) core->hooks.toast(core->hooks.ctx, text);
}

static void cancel_pending_media(PlayerCore *core) {
    if (!core || !core->playback.pending_path[0]) return;
    core->playback.pending_path[0] = 0;
    core->playback.pending_seek = 0.0;
    web_media_cancel_wait();
}

/* Start audio for `path` (or queue an async WASM remote fetch when not yet
 * materialized in MEMFS).  Returns 0 started, 1 buffering, -1 error. */
static int start_track_audio(PlayerCore *core, const char *path, double seek) {
    int ready = web_media_ensure(path);
    if (ready == 0) {
        snprintf(core->playback.pending_path, sizeof(core->playback.pending_path),
                 "%s", path);
        core->playback.pending_seek = seek;
        core->playback.playing = 0;
        toast(core, "@i18n:PLAY_BUFFERING");
        return 1;
    }
    core->playback.pending_path[0] = 0;
    core->playback.pending_seek = 0.0;
    if (ready < 0) return -1;
    int rc = seek > 0.0 ? audio_start_at(path, seek) : audio_start(path);
    if (rc != 0) return -1;
    audio_set_volume(core->volume);
    core_queue_arm_engine(core);
    return 0;
}

static void save_session(PlayerCore *core) {
    if (core) session_save(core);
}

/* State half of the old `apply_track()`: point the transport at the row and
 * adopt its duration.  The frontend refreshes its title rows and album art
 * from the CORE_DIRTY_TRACK notification. */
static void bind_track(PlayerCore *core) {
    if (!core || core->playback.song < 0) return;
    const LibraryTrack *t = library_get(core->playback.song);
    if (!t) return;
    snprintf(core->playback.now_title, sizeof(core->playback.now_title), "%s",
             t->title);
    core->playback.duration = t->duration;
}

/* Copy the current row's metadata so the transport and the session writer
 * never dereference a library snapshot that a rescan may replace. */
static void sync_meta(PlayerCore *core) {
    const LibraryTrack *t = library_get(core->playback.song);
    if (!t) return;
    snprintf(core->meta.audio_title, sizeof(core->meta.audio_title), "%s",
             t->title);
    snprintf(core->meta.audio_artist, sizeof(core->meta.audio_artist), "%s",
             t->artist);
    snprintf(core->meta.audio_album, sizeof(core->meta.audio_album), "%s",
             t->album);
    snprintf(core->meta.audio_format, sizeof(core->meta.audio_format), "%s",
             t->format);
    snprintf(core->meta.audio_file, sizeof(core->meta.audio_file), "%s",
             t->path);
    snprintf(core->playback.now_title, sizeof(core->playback.now_title), "%s",
             t->title);
}

void core_boot(PlayerCore *core, int volume) {
    if (!core) return;
    int n = library_count();
    int first = -1;
    for (int i = 0; i < n; i++) {
        const LibraryTrack *t = library_get(i);
        if (t && !t->ignored) {
            first = i;
            break;
        }
    }
    core->playback.song = first;
    core->playback.elapsed = 0;
    core->playback.duration = first >= 0 ? library_get(first)->duration : 0;
    core->playback.playing = 0;
    /* The boot selection is what a cold frontend renders before any
     * session/queue command: bind its title and metadata here, otherwise
     * now_title stays NULL (and core_select_first_if_idle() early-returns
     * because song is already set).  The split shell's status bar showed an
     * empty title on every cold boot because of this (ADR-0100 Phase 3). */
    if (first >= 0) {
        bind_track(core);
        sync_meta(core);
        web_media_prefetch(core->meta.audio_file);
    }
    if (volume >= 0) core->volume = volume;
    core->lib.last_count = library_visible_count();
}

void core_note_library_count(PlayerCore *core, int visible) {
    if (core) core->lib.last_count = visible;
}

void core_note_scanning(PlayerCore *core, int scanning) {
    /* Assign, not "set only": the scan-settled path clears it again. */
    if (core) core->lib.was_scanning = scanning ? 1 : 0;
}

int core_library_count(const PlayerCore *core) {
    return core ? core->lib.last_count : 0;
}

int core_scanning_since_boot(const PlayerCore *core) {
    return core ? core->lib.was_scanning : 0;
}

void core_select_first_if_idle(PlayerCore *core) {
    if (!core) return;
    if (core->playback.song >= 0) return;
    core_queue_sync_library(core);
    if (core->queue.order_count <= 0) return;
    core_select_index(core, core->queue.order[0], 0);
}

int core_rebind_track_path(PlayerCore *core, const char *path) {
    if (!core || !path || !*path) return 0;
    int idx = library_find_path(path);
    if (idx < 0) return 0;
    core->playback.song = idx;
    core->queue.order_pos = core_queue_pos_of(core, idx);
    return 1;
}

void core_clear_track(PlayerCore *core) {
    if (!core) return;
    cancel_pending_media(core);
    audio_stop();
    core->playback.playing = 0;
    core->playback.song = -1;
    core->playback.now_title[0] = 0;
    core->playback.elapsed = 0;
    core->playback.duration = 0;
    memset(&core->meta, 0, sizeof(core->meta));
    core->lib.last_count = 0;
    core_queue_reset(core);
    notify(core, CORE_DIRTY_CLEARED | CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS |
                     CORE_DIRTY_STATUS);
}

void core_forget_track(PlayerCore *core) {
    if (!core) return;
    core->playback.playing = 0;
    core->playback.song = -1;
    core->playback.now_title[0] = 0;
    core->playback.elapsed = 0;
    core->playback.duration = 0;
    memset(&core->meta, 0, sizeof(core->meta));
}

void core_suspend_audio(PlayerCore *core) {
    if (!core) return;
    if (audio_active()) {
        double pos = audio_position_seconds();
        if (pos >= 0) {
            int p = (int)(pos + 0.5);
            if (p < 0) p = 0;
            if (core->playback.duration > 0 && p > core->playback.duration)
                p = core->playback.duration;
            core->playback.elapsed = p;
        }
        audio_stop();
    }
    core->playback.playing = 0;
    notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS);
    /* Entering mem closes the PCM and stops all timers, so the last 5 s tick
     * may never run again: write the position now (ADR-0081). */
    save_session(core);
}

int core_external_output_blocks(PlayerCore *core) {
    if (!audio_external_output_active()) return 0;
    if (audio_mix_active()) return 0;
    toast(core, "@i18n:PLAY_EXT_BUSY");
    return 1;
}

void core_select_index(PlayerCore *core, int idx, int autoplay) {
    int n = library_count();
    if (!core || n <= 0) return;
    core_queue_sync_library(core);
    core->playback.song = (idx % n + n) % n;
    core->queue.order_pos = core_queue_pos_of(core, core->playback.song);
    core->playback.elapsed = 0;
    core->playback.playing = autoplay ? 1 : 0;
    cancel_pending_media(core);
    audio_stop();
    bind_track(core);
    const LibraryTrack *t = library_get(core->playback.song);
    if (!t) return;
    sync_meta(core);
    notify(core, CORE_DIRTY_TRACK);
    notify(core, CORE_DIRTY_PROGRESS | CORE_DIRTY_PLAY | CORE_DIRTY_STATUS);
    if (autoplay) {
        int sr = start_track_audio(core, t->path, 0.0);
        if (sr < 0) {
            core->playback.playing = 0;
            notify(core, CORE_DIRTY_PLAY);
            toast(core, "@i18n:PLAY_START_ERR");
        } else if (sr > 0) {
            notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_STATUS);
        } else {
            audio_set_volume(core->volume);
            core_queue_arm_engine(core);
        }
    } else {
        web_media_prefetch(t->path);
        notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_STATUS);
    }
    notify(core, CORE_DIRTY_QUEUE);
    save_session(core);
}

int core_play_row(PlayerCore *core, int row) {
    if (!core || row < 0 || row >= core->queue.order_count) return 0;
    core_play_index(core, core->queue.order[row]);
    /* core_select_index() positions by track index (first occurrence); the
     * user clicked this exact row, so keep it (spec I01). */
    core->queue.order_pos = row;
    notify(core, CORE_DIRTY_QUEUE);
    return 1;
}

void core_play_index(PlayerCore *core, int idx) {
    if (!core || core_external_output_blocks(core)) return;
    core_select_index(core, idx, 1);
}

void core_stop_at_end(PlayerCore *core) {
    if (!core) return;
    core->playback.elapsed = core->playback.duration;
    core->playback.playing = 0;
    audio_stop();
    notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS);
}

void core_advance(PlayerCore *core, int auto_end) {
    if (!core) return;
    core_queue_sync_library(core);
    int n = core->queue.order_count;
    if (n <= 0) return;
    if (auto_end && core->playback.play_mode == MODE_PAUSE) {
        core_stop_at_end(core);
        return;
    }
    if (auto_end && core->playback.play_mode == MODE_ONE) {
        core->playback.elapsed = 0;
        if (core->meta.audio_file[0]) {
            audio_restart();
            core_queue_arm_engine(core);
        }
        notify(core, CORE_DIRTY_PROGRESS);
        return;
    }
    int next = core->queue.order_pos + 1;
    if (next >= n) {
        if (core->playback.play_mode == MODE_SHUFFLE) {
            core_queue_shuffle(core, 2);
            next = 0;
        } else if (auto_end) {
            core_stop_at_end(core);
            return;
        } else {
            next = 0;
        }
    }
    core_play_index(core, core->queue.order[next]);
}

void core_prev(PlayerCore *core) {
    if (!core) return;
    core_queue_sync_library(core);
    int n = core->queue.order_count;
    if (n <= 0) return;
    if (core->playback.elapsed > 3) {
        core->playback.elapsed = 0;
        if (audio_active()) audio_seek(0.0);
        notify(core, CORE_DIRTY_PROGRESS);
        return;
    }
    int prev = core->queue.order_pos - 1;
    if (prev < 0) prev = n - 1;
    core_play_index(core, core->queue.order[prev]);
}

void core_adopt_track(PlayerCore *core, const char *path, int start_audio) {
    if (!core || !path || !*path) return;
    int idx = library_find_path(path);
    if (idx < 0) {
        LOG_I("core", "auto track not in library: %s\n", path);
        return;
    }
    const LibraryTrack *t = library_get(idx);
    if (!t) return;

    core->playback.song = idx;
    core->queue.order_pos = core_queue_pos_of(core, idx);
    core->playback.elapsed = 0;
    LOG_I("core", "auto track %s\n", t->path);
    bind_track(core);
    sync_meta(core);
    notify(core, CORE_DIRTY_TRACK);

    if (start_audio) {
        int sr = start_track_audio(core, t->path, 0.0);
        if (sr < 0) {
            core->playback.playing = 0;
            toast(core, "@i18n:PLAY_START_ERR");
        } else {
            core->playback.playing = (sr == 0) ? 1 : 0;
        }
    } else {
        core->playback.playing = audio_active() ? 1 : 0;
        if (core->playback.playing) core_queue_arm_engine(core);
    }
    notify(core, CORE_DIRTY_PROGRESS | CORE_DIRTY_PLAY | CORE_DIRTY_STATUS);
    notify(core, CORE_DIRTY_QUEUE);
}

void core_tick_audio(PlayerCore *core) {
    if (!core) return;
    char ready_path[sizeof(core->playback.pending_path)];
    int ready_ok = 0;
    if (web_media_take_ready(ready_path, sizeof(ready_path), &ready_ok)) {
        if (core->playback.pending_path[0] &&
            !strcmp(core->playback.pending_path, ready_path)) {
            double seek = core->playback.pending_seek;
            core->playback.pending_path[0] = 0;
            core->playback.pending_seek = 0.0;
            if (!ready_ok) {
                toast(core, "@i18n:PLAY_LOAD_ERR");
            } else if ((seek > 0.0 ? audio_start_at(ready_path, seek)
                                   : audio_start(ready_path)) == 0) {
                core->playback.playing = 1;
                audio_set_volume(core->volume);
                core_queue_arm_engine(core);
                notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_STATUS);
            } else {
                toast(core, "@i18n:PLAY_START_ERR");
            }
        }
    }
    /* A dead output (A2DP disconnect, PCM write error) is not EOS: keep the
     * current track and pause instead of advancing to the next one. */
    if (audio_output_error()) {
        int pos = (int)(audio_position_seconds() + 0.5);
        if (pos < 0) pos = 0;
        if (core->playback.duration > 0 && pos > core->playback.duration)
            pos = core->playback.duration;
        if (pos > core->playback.elapsed) core->playback.elapsed = pos;
        if (core->playback.playing) {
            core->playback.playing = 0;
            LOG_I("audio", "output error: paused at %ds\n",
                  core->playback.elapsed);
            notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS);
            toast(core, "@i18n:PLAY_OUT_INTERRUPTED");
        }
        return;
    }

    char changed[sizeof(core->meta.audio_file)];
    if (audio_take_auto_next(changed, sizeof(changed))) {
        core_adopt_track(core, changed, 1);
        return;
    }
    if (audio_take_track_change(changed, sizeof(changed))) {
        core_adopt_track(core, changed, 0);
        return;
    }
    if (audio_take_eos()) {
        if (core->playback.playing) core_advance(core, 1);
        return;
    }
    if (!core->playback.playing || core->playback.seeking) return;

    if (audio_active()) {
        int pos = (int)(audio_position_seconds() + 0.5);
        if (pos < 0) pos = 0;
        if (pos > core->playback.duration) pos = core->playback.duration;
        if (pos == core->playback.elapsed) return;
        core->playback.elapsed = pos;
    } else if (core->playback.elapsed < core->playback.duration) {
        core->playback.elapsed++;
    }
    notify(core, CORE_DIRTY_PROGRESS);
}

void core_play_path(PlayerCore *core, const char *path) {
    if (!core || !path || !*path) return;
    int idx = library_find_path(path);
    if (idx >= 0) {
        core_queue_reset(core);
        core_play_index(core, idx);
        return;
    }
    LOG_I("album", "path not in library: %s\n", path);
}

void core_set_playing(PlayerCore *core, int play) {
    if (!core || library_count() <= 0) return;
    if (play && core_external_output_blocks(core)) return;
    if (play == core->playback.playing && (!play || audio_active())) return;
    /* Hardware play/pause from idle: start the selected (or first) track
     * instead of only flipping the flag with no PCM open. */
    if (!core->playback.playing && !core->meta.audio_file[0]) {
        core_queue_sync_library(core);
        int idx = core->playback.song;
        if (idx < 0 && core->queue.order_count > 0) idx = core->queue.order[0];
        if (idx >= 0) {
            LOG_I("media", "play from idle idx=%d\n", idx);
            core_play_index(core, idx);
            return;
        }
    }
    int at_end = !core->playback.playing &&
                 core->playback.elapsed >= core->playback.duration;
    if (at_end) {
        core->playback.elapsed = 0;
        notify(core, CORE_DIRTY_PROGRESS);
        if (core->meta.audio_file[0]) {
            audio_restart();
            core_queue_arm_engine(core);
        }
    }
    int was = core->playback.playing;
    if (!play) {
        cancel_pending_media(core);
        if (!was) return;
        core->playback.playing = 0;
        if (audio_active()) audio_pause();
    } else {
        if (was) return;
        core->playback.playing = 1;
        if (audio_active()) {
            audio_resume();
        } else if (core->meta.audio_file[0]) {
            /* After mem/shutdown the PCM is closed but the track is paused at
             * playback.elapsed; do not restart from 0 (ADR-0034 §6). */
            int sr = start_track_audio(core, core->meta.audio_file,
                                       (double)core->playback.elapsed);
            if (sr != 0) core->playback.playing = 0;
        }
    }
    notify(core, CORE_DIRTY_PLAY);
    save_session(core);
}

void core_toggle_play(PlayerCore *core) {
    if (!core) return;
    core_set_playing(core, !core->playback.playing);
}

void core_stop(PlayerCore *core) {
    if (!core) return;
    cancel_pending_media(core);
    audio_stop();
    core->playback.playing = 0;
    core->playback.elapsed = 0;
    notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS);
    save_session(core);
}

void core_set_mode(PlayerCore *core, int mode) {
    if (!core || mode < 0 || mode >= MODE_COUNT) return;
    int old = core->playback.play_mode;
    if (mode == old) return;
    core->playback.play_mode = mode;
    if (mode == MODE_SHUFFLE) {
        core_queue_shuffle(core, 1);
    } else if (old == MODE_SHUFFLE) {
        core_queue_unshuffle(core);
    }
    core_queue_arm_engine(core);
    notify(core, CORE_DIRTY_MODE);
    save_session(core);
}

void core_next_delta(PlayerCore *core, int delta) {
    if (!core || library_count() <= 0) return;
    if (core_external_output_blocks(core)) return;
    core_queue_sync_library(core);
    /* No current track: next/prev should start the first/last one instead of
     * advancing from an invalid queue position. */
    if (core->playback.song < 0 || !core->meta.audio_file[0]) {
        int n = core->queue.order_count;
        if (n <= 0) return;
        int idx = core->queue.order[delta < 0 ? n - 1 : 0];
        LOG_I("media", "%s from idle idx=%d\n", delta < 0 ? "prev" : "next", idx);
        core_play_index(core, idx);
        return;
    }
    if (delta < 0) core_prev(core);
    else core_advance(core, 0);
}

void core_cycle_mode(PlayerCore *core) {
    if (!core) return;
    int old = core->playback.play_mode;
    core->playback.play_mode = (core->playback.play_mode + 1) % MODE_COUNT;
    if (core->playback.play_mode == MODE_SHUFFLE) {
        core_queue_shuffle(core, 1); /* current track becomes first */
    } else if (old == MODE_SHUFFLE) {
        /* Restore the album/folder/m3u base order, not the whole library. */
        core_queue_unshuffle(core);
    }
    /* The gapless next path follows the mode and the (possibly restored)
     * order; MODE_PAUSE clears it, MODE_ONE points at the current track. */
    core_queue_arm_engine(core);
    notify(core, CORE_DIRTY_MODE);
    static const char *labels[MODE_COUNT] = {
        "@i18n:MODE_PAUSE", "@i18n:MODE_SEQ", "@i18n:MODE_SHUFFLE",
        "@i18n:MODE_ONE"
    };
    LOG_I("core", "mode=%s\n", labels[core->playback.play_mode]);
    toast(core, labels[core->playback.play_mode]);
    save_session(core);
}

void core_seek_to(PlayerCore *core, int seconds) {
    if (!core) return;
    if (seconds < 0) seconds = 0;
    if (core->playback.duration > 0 && seconds > core->playback.duration)
        seconds = core->playback.duration;
    core->playback.elapsed = seconds;
    core->playback.seeking = 0;
    if (core->meta.audio_file[0]) audio_seek((double)seconds);
    notify(core, CORE_DIRTY_PROGRESS);
    save_session(core);
}

void core_seek_preview(PlayerCore *core, int x, int w) {
    if (!core || w <= 0) return;
    core->playback.seeking = 1;
    core->playback.elapsed =
        (int)((int64_t)x * core->playback.duration / w);
    notify(core, CORE_DIRTY_PROGRESS);
}

void core_seek_commit(PlayerCore *core) {
    if (!core) return;
    core->playback.seeking = 0;
    if (core->meta.audio_file[0]) audio_seek((double)core->playback.elapsed);
    save_session(core);
}
