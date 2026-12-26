/* core/route.h - volume, output routing, headphone jack and AVRCP ownership.
 *
 * Split out of ui/ui_volume_bt.c (ADR-0098 Phase 1).  This is the part of the
 * old file that decides *what the hardware does*: push the 0..120 master
 * volume to the DAC and/or the A2DP peer, switch the PCM between the internal
 * DAC and a BlueALSA device, own the receiver-mode volume identity, and turn a
 * headphone unplug into "pause where the listener was" (ADR-0065).
 *
 * What stays in UI: the volume popup's fader hooks, the level meter (it reads
 * whichever page is open) and the widget refreshers.
 */
#ifndef PLAYER_CORE_ROUTE_H
#define PLAYER_CORE_ROUTE_H

#include "daemon/core/player.h"

/* Push the current master volume to the hardware and, per the pure
 * `audio_policy_volume_route()` plan, through AVRCP to the BT peer/receiver. */
void core_apply_volume(PlayerCore *core);

/* Set the numeric volume (0..120), remember it and notify CORE_DIRTY_VOLUME. */
void core_set_volume(PlayerCore *core, int value);

/* Volume key step: `dir` is +1/-1, the step comes from volume_state_step(). */
void core_adjust_volume(PlayerCore *core, int dir);

/* High gain doubles the amplifier step; halve the numeric volume on the
 * off -> on edge so the change does not double the loudness.  Round up so
 * volume 1 stays audible instead of silently muting. */
void core_halve_volume(PlayerCore *core);

/* Report the headphone jack state (-1 unknown, 0 unplugged, 1 plugged).  An
 * unplug pauses the current track when the internal DAC is the active output;
 * USB DAC, BT source and BT receiver keep playing.  Re-plugging never resumes
 * playback by itself. */
void core_set_headphone(PlayerCore *core, int state);

/* Switch the ALSA PCM between the internal DAC and a connected A2DP peer.
 * ADR-0023 requires mode exclusivity: stop the old stream, select the new
 * PCM, then resume at the same audible position. */
void core_set_bt_output(PlayerCore *core, const char *address, int sample_rate);

/* Switch the exclusive audio output between the internal DAC and a connected
 * AirPlay Sender peer (ADR-0102 D5/D7). */
void core_set_airplay_output(PlayerCore *core, const char *peer_id,
                             int sample_rate);

/* A frontend moved a mix source fader.  Applies the Q20 gain and, for the
 * receiver's external source, pushes the AVRCP level and arms the readback
 * suppression window (the fader *is* the phone's level in mix mode). */
void core_set_mix_fader(PlayerCore *core, int source, int gain_q20);

/* An external output mode (USB DAC / BT receiver) is taking the DAC: stop the
 * local stream and pause the transport, keeping the position. */
void core_pause_for_external(PlayerCore *core);

/* Receiver mode (ADR-0086): the phone's AVRCP level and the local DAC level
 * are one volume.  A local change is pushed to the phone and remembered, so
 * the 2 s readback cannot undo it before our own write lands. */
void core_sink_volume_push(PlayerCore *core);

/* The phone's volume buttons changed BlueALSA's sink PCM volume via AVRCP.
 * Throttled by the same suppression window as the source direction. */
void core_sync_sink_volume(PlayerCore *core, int level);

/* The headset's own volume buttons changed the source A2DP PCM volume via
 * AVRCP: mirror that into the UI without writing it back. */
void core_sync_bt_volume(PlayerCore *core, int level);
/* A new A2DP transport (even to the same peer): adopt its volume again. */
void core_note_bt_connected(PlayerCore *core);

#endif /* PLAYER_CORE_ROUTE_H */
