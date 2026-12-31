/* core/snapshot.c - the state snapshot shared by every transport.
 *
 * The socket server (rpc_events.c) and the in-process build (rpc_inline.c)
 * serialize exactly the same fields from the same PlayerCore, so a wasm build
 * and a split build cannot describe the state differently.
 */
#define _GNU_SOURCE
#include "daemon/core/snapshot.h"
#include "daemon/core/eq_service.h"

#include <stdio.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/mix.h"
#include "daemon/core/queue.h"
#include "daemon/core/settings.h"
#include "daemon/rpc/rpc.h"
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

static const char *mode_name(int mode) {
    switch (mode) {
    case MODE_PAUSE: return "pause";
    case MODE_SEQ: return "seq";
    case MODE_SHUFFLE: return "shuffle";
    case MODE_ONE: return "one";
    default: return "seq";
    }
}

void core_write_playback(PlayerCore *core, JsonWriter *w) {
    json_obj_open(w, "playback");
    json_int(w, "song", core->playback.song);
    json_str(w, "title", core->playback.now_title);
    /* Track metadata for the first frame (a cold-boot frontend paints before
     * library.list finishes). */
    const LibraryTrack *t =
        core->playback.song >= 0 ? library_get(core->playback.song) : NULL;
    json_str(w, "artist", t ? t->artist : "");
    json_str(w, "album", t ? t->album : "");
    json_str(w, "state", core->playback.playing ? "playing" : "paused");
    json_int(w, "elapsed_ms", (long long)core->playback.elapsed * 1000);
    json_int(w, "duration_ms", (long long)core->playback.duration * 1000);
    json_str(w, "mode", mode_name(core->playback.play_mode));
    json_int(w, "seeking", core->playback.seeking);
    json_str(w, "path", core->meta.audio_file);
    json_obj_close(w);
}

void core_write_queue(PlayerCore *core, JsonWriter *w) {
    json_obj_open(w, "queue");
    json_int(w, "count", core->queue.order_count);
    json_int(w, "pos", core->queue.order_pos);
    json_int(w, "custom", core->queue.order_custom);
    json_str(w, "label", core->queue.order_label);
    json_int(w, "epoch", (long long)core->queue.queue_epoch);
    json_int(w, "generation", (long long)library_generation());
    json_int(w, "shuffled", core->queue.shuffled);
    /* The rows themselves, not just the summary: a frontend that only knows
     * `count` cannot show the playlist or map a row to a track, and sending
     * the library index as a row plays the wrong song (2026-12-03 review
     * P0-03).  The queue is capped at LIBRARY_MAX_TRACKS, so this is
     * ~350 KiB worst case and still well under RPC_MAX_LINE. */
    json_arr_open(w, "order");
    int rows = core->queue.order_count;
    if (rows < 0) rows = 0;
    if (rows > LIBRARY_MAX_TRACKS) rows = LIBRARY_MAX_TRACKS;
    for (int i = 0; i < rows; i++) json_int(w, NULL, core->queue.order[i]);
    json_arr_close(w);
    json_obj_open(w, "origin");
    json_int(w, "kind", core->queue.origin.kind);
    json_str(w, "arg", core->queue.origin.arg);
    json_str(w, "arg2", core->queue.origin.arg2);
    json_int(w, "scroll_y", core->queue.origin.scroll_y);
    json_int(w, "parent_scroll_y", core->queue.origin.parent_scroll_y);
    json_str(w, "trail", core->queue.origin.trail);
    json_obj_close(w);
    json_obj_close(w);
}

void core_write_snapshot(PlayerCore *core, JsonWriter *w) {
    if (!core || !w) return;
    json_int(w, "protocol_version", RPC_PROTOCOL_VERSION);
    json_str(w, "device", DEVICE_NAME);
    json_obj_open(w, "panel");
    json_int(w, "width", PANEL_W);
    json_int(w, "height", PANEL_H);
    json_obj_close(w);
    json_arr_open(w, "capabilities");
    const char *caps[] = { "bt_source", "bt_sink", "usbdac", "mix", "ums",
                           NULL };
    for (int i = 0; caps[i]; i++) json_str(w, NULL, caps[i]);
    if (core_eq_available()) json_str(w, NULL, "hw_peq");
#ifndef MUSICOS_WASM
    json_str(w, NULL, "dsp");
#endif
    json_arr_close(w);

    core_write_playback(core, w);
    core_write_queue(core, w);

    json_obj_open(w, "volume");
    json_int(w, "value", core->volume);
    json_int(w, "loudness", audio_loudness_enabled());
    json_int(w, "mix_active", audio_mix_active());
    json_obj_close(w);

    json_obj_open(w, "route");
    json_str(w, "pcm", audio_pcm_device());
    json_str(w, "bt_output", core->bt_output);
    json_int(w, "headphone", core->headphone);
    json_int(w, "external", audio_external_output_active());
    json_obj_close(w);

    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    json_obj_open(w, "library");
    json_int(w, "tracks", library_count());
    json_int(w, "visible", library_visible_count());
    json_int(w, "scanning", library_scanning());
    json_int(w, "scan_done", scan_done);
    json_int(w, "scan_total", scan_total);
    json_obj_close(w);

    json_obj_open(w, "settings");
    json_int(w, "count", core_settings_count());
    json_obj_close(w);
}
