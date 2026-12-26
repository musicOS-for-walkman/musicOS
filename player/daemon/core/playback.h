/* core/playback.h - the headless transport: track selection, start/pause,
 * next/prev, gapless adoption, seek and the 10 Hz engine tick.
 *
 * Split out of ui/ui_playback.c (ADR-0098 Phase 1).  This module owns *what
 * plays next*; it never touches a widget.  A frontend passes itself in as
 * `PlayerCore.hooks` and gets one bitmask callback per state change, which is
 * the same shape the Phase 2 JSON-RPC events will use.
 *
 * Thread: every entry point here runs on the loop thread (the one driving
 * core_tick_audio()).  The audio engine itself is the `audio/` module, which
 * is already LVGL-free.
 */
#ifndef PLAYER_CORE_PLAYBACK_H
#define PLAYER_CORE_PLAYBACK_H

#include "daemon/core/player.h"

/* Boot-time state: no track playing, the first visible library row selected,
 * the volume restored from volume_state.  Runs before the frontend exists, so
 * it never calls a hook. */
void core_boot(PlayerCore *core, int volume);

/* Library-poll bookkeeping.  The shell keeps the scan/refresh UI; the core
 * owns the counters so a second frontend reads the same state. */
void core_note_library_count(PlayerCore *core, int visible);
void core_note_scanning(PlayerCore *core, int scanning);
int  core_library_count(const PlayerCore *core);
int  core_scanning_since_boot(const PlayerCore *core);

/* Select the first queue row when nothing is selected yet (boot scan done,
 * player still idle).  No-op when a track is already loaded. */
void core_select_first_if_idle(PlayerCore *core);

/* Re-bind the current track after a rescan: keeps `song` when the path still
 * exists, otherwise reports 0.  The caller decides what to do on 0. */
int  core_rebind_track_path(PlayerCore *core, const char *path);

/* Drop the current track (SD removed, library rebuilt, UMS): stops the engine,
 * clears playback + metadata, resets the queue and notifies the shell. */
void core_clear_track(PlayerCore *core);

/* Clear only the selection/metadata, leaving the engine and the queue alone
 * (the caller rebuilds the queue and selects a new row right after). */
void core_forget_track(PlayerCore *core);

/* Mem suspend (ADR-0034 §6): snapshot the audible position into playback
 * state, close the PCM and stay paused so a later play resumes there. */
void core_suspend_audio(PlayerCore *core);

/* Load library index `idx` and optionally start it.  Autoplay stops the old
 * stream first; `autoplay == 0` only prepares the track (session restore). */
void core_select_index(PlayerCore *core, int idx, int autoplay);

/* Select and start `idx`, unless an external output (USB DAC / BT receiver)
 * owns the route and mix mode is off. */
void core_play_index(PlayerCore *core, int idx);
int core_play_row(PlayerCore *core, int row);

/* 1 when an exclusive external output blocks local playback; shows the
 * explanatory toast as a side effect (the old UI behaviour). */
int core_external_output_blocks(PlayerCore *core);

/* Play/pause toggle, including play-from-idle, restart-at-end and the
 * resume-at-saved-position path after a mem suspend. */
void core_toggle_play(PlayerCore *core);

/* Explicit transport state (the control plane's playback.play/pause).  Same
 * restart-at-end and resume-at-position rules as the toggle. */
void core_set_playing(PlayerCore *core, int play);

/* Stop: close the PCM and rewind to the start of the current track. */
void core_stop(PlayerCore *core);

/* Select one of MODE_PAUSE / MODE_SEQ / MODE_SHUFFLE / MODE_ONE, applying the
 * same shuffle/unshuffle transitions as the mode button. */
void core_set_mode(PlayerCore *core, int mode);

/* Hardware/media-key next/prev.  From idle this starts the first/last row
 * instead of advancing an invalid queue position. */
void core_next_delta(PlayerCore *core, int delta);

/* Queue advance.  `auto_end` is the engine's EOF path (honours ONE/PAUSE and
 * stops at the end of a sequential queue); the manual path wraps around. */
void core_advance(PlayerCore *core, int auto_end);

/* Previous track, or restart the current one when past the 3 s guard. */
void core_prev(PlayerCore *core);

/* Stop at the end of the current track: keep the position and pause. */
void core_stop_at_end(PlayerCore *core);

/* Adopt a track that the audio engine advanced to (gapless next or a
 * cross-spec auto-next).  `start_audio` opens a new PCM for the latter. */
void core_adopt_track(PlayerCore *core, const char *path, int start_audio);

/* Start a track by path (media keys / --play).  Resets the queue to the whole
 * library when the path is in it; ignored otherwise. */
void core_play_path(PlayerCore *core, const char *path);

/* 10 Hz engine tick: output errors, gapless auto-next, EOS and the elapsed
 * second.  The frontend's own per-tick widget work stays in its timer. */
void core_tick_audio(PlayerCore *core);

/* Mode button: PAUSE -> SEQ -> SHUFFLE -> ONE.  Shuffling in/out of the queue
 * happens here, and the new mode's label is pushed as a toast. */
void core_cycle_mode(PlayerCore *core);

/* Jump to an absolute position (the control plane's playback.seek).  Clamped
 * to the track; seeks the live stream when one is open. */
void core_seek_to(PlayerCore *core, int seconds);

/* Progress-bar scrub: preview updates elapsed without opening a stream;
 * commit seeks the live stream and persists the session. */
void core_seek_preview(PlayerCore *core, int x, int w);
void core_seek_commit(PlayerCore *core);

#endif /* PLAYER_CORE_PLAYBACK_H */
