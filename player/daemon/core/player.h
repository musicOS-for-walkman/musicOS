/* core/player.h - the headless player domain state (ADR-0098 Phase 1).
 *
 * Everything in this header used to live inside `PlayerUI` (ui/ui.h), which
 * made the playback state machine unreachable without a screen: `session.c`
 * had to include the LVGL UI header to read the current track, and the
 * queue/volume/routing business logic was interleaved with widget updates.
 *
 * The rule for this file and every core/ module: zero LVGL, zero EGL/GLES2,
 * zero ui_/page_ symbols.  `make lint` (A1/A4) enforces it.
 *
 * Ownership:
 *   - `PlayerCore` owns the playback state, the play queue, the current
 *     track's metadata copy, the volume/routing values and the suppression
 *     clocks for the AVRCP readbacks;
 *   - a frontend (today the in-process LVGL shell, later `musicos-shell` over
 *     JSON-RPC) only reads this state and calls core_* entry points.  It must
 *     never write a field directly.
 */
#ifndef PLAYER_CORE_PLAYER_H
#define PLAYER_CORE_PLAYER_H

#include <stdint.h>

#include "daemon/library/library.h"
#include "daemon/core/queue_origin.h"

/* Play mode values: the order/repeat state machine is shared by the shell
 * (mode button, labels) and the playback module (queue advance). */
#define MODE_PAUSE   0
#define MODE_SEQ     1
#define MODE_SHUFFLE 2
#define MODE_ONE     3
#define MODE_COUNT   4

/* Playback state: what is loaded, how far in, and how the queue advances. */
typedef struct {
    int song;            /* library index, -1 when nothing is loaded */
    int elapsed;         /* seconds */
    int duration;        /* seconds */
    int playing;
    int seeking;
    int shuffle;
    int repeat;
    int play_mode;
    char now_title[128];     /* a copy: library strings die with the snapshot */
    char pending_path[512];  /* async remote track currently buffering (WASM) */
    double pending_seek;
} PlaybackState;

typedef struct {
    int order[LIBRARY_MAX_TRACKS];
    int order_pos;
    int order_count;
    /* A temporary playlist (album, artist, folder or m3u) owns order[].
     * order_custom == 0 means "the whole library in library order". */
    int order_custom;
    /* Display name of a custom queue; empty falls back to 队列/音乐库. */
    char order_label[128];
    /* order[] is a shuffle of saved_order[].  Leaving shuffle restores the
     * base queue instead of discarding an album/folder playlist. */
    int shuffled;
    int saved_order[LIBRARY_MAX_TRACKS];
    int saved_count;
    int saved_custom;
    /* The shuffle pass that produced order[]: seed, anchor placement (0 none,
     * 1 first row, 2 last row) and the track it was anchored on.  The session
     * file stores this triple instead of the permutation so a restored queue
     * replays exactly (ADR-0081).  seed == 0 means "not shuffled". */
    uint32_t shuffle_seed;
    int shuffle_swap;
    int shuffle_anchor;      /* library index, -1 when unknown */
    /* Bumped whenever order[]/custom/label/origin changes.  The session writer
     * uses it to keep the (possibly whole-library) queue snapshot off the 5 s tick
     * and write it only when the queue really moved. */
    unsigned queue_epoch;
    /* Page/scroll that created this custom queue; NONE for whole library. */
    QueueOrigin origin;
} PlayQueue;

/* Copy of the current track's metadata.  The library snapshot can be
 * reloaded under the player (rescan); the playback path keeps its own copy so
 * the transport and the session writer never dereference a stale row. */
typedef struct {
    char audio_title[128];
    char audio_artist[128];
    char audio_album[128];
    char audio_format[64];
    char audio_file[512];
} AudioMeta;

/* Library poll bookkeeping: the 10 Hz tick compares the visible track count
 * against the last published one to notice a finished scan. */
typedef struct {
    int last_count;
    int was_scanning;
} LibraryPollState;

/* What changed, delivered to the frontend as one bitmask.  A coarse mask
 * keeps the core/frontend contract small today and maps 1:1 onto the
 * notification events of the Phase 2 JSON-RPC protocol. */
enum {
    /* A new track is loaded: refresh the title rows, the album art and the
     * duration (the frontend re-reads playback/meta from the core). */
    CORE_DIRTY_TRACK    = 1u << 0,
    /* playback.elapsed / playback.duration moved. */
    CORE_DIRTY_PROGRESS = 1u << 1,
    /* playback.playing changed: transport glyphs and the output state. */
    CORE_DIRTY_PLAY     = 1u << 2,
    /* The global status bar (transport line / clock band) must repaint. */
    CORE_DIRTY_STATUS   = 1u << 3,
    /* The play queue rows changed (order_set/pos/label/origin/epoch). */
    CORE_DIRTY_QUEUE    = 1u << 4,
    /* play_mode changed: the mode glyph and its label. */
    CORE_DIRTY_MODE     = 1u << 5,
    /* volume (or a mix source fader) changed: slider, status bar, popup. */
    CORE_DIRTY_VOLUME   = 1u << 6,
    /* No track: the title rows, album art and transport go empty. */
    CORE_DIRTY_CLEARED  = 1u << 7,
};

/* Frontend binding installed by the shell that renders this core.  Kept
 * optional: a headless test may leave every hook NULL, and core only ever
 * calls through these pointers to reach a screen. */
typedef struct {
    /* State changed; `dirty` is a CORE_DIRTY_* mask.  Called synchronously,
     * so the shell sees exactly the steps the old in-process UI did. */
    void (*changed)(void *ctx, unsigned dirty);
    /* Transient user-facing message (toast). */
    void (*toast)(void *ctx, const char *text);
    void *ctx;               /* the frontend instance (PlayerUI today) */
} PlayerCoreHooks;

/* The full domain state.  A frontend reads it; only core/ writes it. */
typedef struct {
    PlaybackState playback;
    PlayQueue queue;
    AudioMeta meta;
    LibraryPollState lib;

    int volume;              /* 0..120 hardware volume steps */
    /* Headphone jack presence: -1 unknown, 0 unplugged, 1 plugged.  The app
     * polls the codec switch class and reports transitions through
     * core_set_headphone(); unplugging pauses local playback. */
    int headphone;
    /* Output route selected by the BT app-layer poll: "" means the internal
     * DAC ("hw:0,0"), otherwise the connected A2DP peer address. */
    char bt_output[18];
    /* Connected AirPlay Sender peer ID when output is routed over AirPlay
     * (mutually exclusive with bt_output and external input modes, ADR-0102). */
    char airplay_output[32];
    /* Monotonic ms of the last player-initiated BT volume write.  A readback
     * snapshot from BlueALSA can lag that write; ignore it briefly so the UI
     * does not jump back to the old headset volume. */
    uint32_t bt_volume_set_at;
    /* New A2DP peer: adopt its AVRCP volume before the first local push, so a
     * high local level cannot blast the speaker on connect. */
    int bt_volume_adopt;
    int bt_volume_candidate;         /* last AVRCP level while adopting */
    uint32_t bt_volume_candidate_ms;
    /* Last local volume change in receiver mode: the 2 s AVRCP readback must
     * not undo a key press before our own write reaches the phone. */
    uint32_t sink_volume_set_at;

    /* The frontend currently rendering this core (NULL for headless tests). */
    PlayerCoreHooks hooks;
} PlayerCore;

/* Zero the state and install the defaults the old `player_ui_init()` wrote by
 * hand: no loaded track, sequential mode, unknown jack state, no shuffle
 * anchor.  Volume is NOT defaulted here - it comes from volume_state_load()
 * and the caller applies it right after. */
void player_core_init(PlayerCore *core);

/* Install (or replace) the frontend binding.  Safe with `hooks` == NULL or an
 * all-NULL table. */
void core_set_hooks(PlayerCore *core, const PlayerCoreHooks *hooks);

/* Milliseconds on CLOCK_MONOTONIC, truncated to 32 bits.  The core modules
 * used lv_tick_get() before ADR-0098; this is the LVGL-free equivalent (same
 * wrap-around arithmetic at the same 3000 ms suppression windows). */
uint32_t core_now_ms(void);

#endif /* PLAYER_CORE_PLAYER_H */
