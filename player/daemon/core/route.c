/* core/route.c - see core/route.h.
 *
 * Moved out of ui/ui_volume_bt.c (ADR-0098 Phase 1).  The bodies and their
 * ordering are unchanged; widget updates became CORE_DIRTY_* notifications
 * and `ui_show_toast()` became `hooks.toast()`.
 */
#define _GNU_SOURCE
#include "daemon/core/route.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_policy.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/jack.h"
#include "daemon/audio/mix.h"
#include "daemon/bt/backend.h"
#include "daemon/airplay/backend.h"
#include "daemon/core/queue.h"
#include "daemon/core/session.h"
#include "daemon/core/volume_fader.h"
#include "shared/log.h"
#include "daemon/audio/volume_state.h"

static void notify(PlayerCore *core, unsigned dirty) {
    if (core && core->hooks.changed) core->hooks.changed(core->hooks.ctx, dirty);
}

static void toast(PlayerCore *core, const char *text) {
    if (core && core->hooks.toast) core->hooks.toast(core->hooks.ctx, text);
}

/* BT source has no local DAC volume: BlueALSA forwards this level through
 * AVRCP, so the headset's own volume follows the slider.  Local playback
 * continues to use the CXD3778GF volume table. */
void core_apply_volume(PlayerCore *core) {
    if (!core) return;
    audio_set_volume(core->volume);
    /* USB DAC may bridge the PC to BlueALSA; in that mode core->bt_output can
     * still be empty because the BT route poll defers while the mode owns the
     * output.  Conversely it can be stale after the peer drops while the mode
     * is active, so the pure policy uses the bridge's live route for that
     * case and the remembered peer otherwise. */
    AudioVolumeRouteInput route = {
        .external_active = audio_external_output_active(),
        .external_is_bt = audio_external_output_is_bt(),
        .bt_source_connected = core->bt_output[0] != 0,
        .airplay_source_connected = core->airplay_output[0] != 0,
        .sink_mode = audio_sink_mode(),
        .mix_open = mix_is_open(),
    };
    AudioVolumeRoutePlan plan = audio_policy_volume_route(&route);
    if (plan.push_bt_source_avrcp && !core->bt_volume_adopt) {
        core->bt_volume_set_at = core_now_ms();
        bt_backend_set_volume(core->volume);
    }
    if (plan.push_airplay_volume) {
        (void)airplay_backend_set_volume(core->volume);
    }
    /* Receiver mode: the phone's AVRCP level is the same volume.  Push the
     * local change back so the 2 s readback cannot snap the DAC to the
     * phone's stale value. */
    if (plan.push_bt_sink_avrcp) core_sink_volume_push(core);
}

void core_set_volume(PlayerCore *core, int value) {
    if (!core) return;
    if (value < 0) value = 0;
    if (value > 120) value = 120;
    core->volume = value;
    core->bt_volume_adopt = 0;   /* an explicit local change wins */
    LOG_I("volume", "core=%d\n", core->volume);
    volume_state_note(core->volume);
    core_apply_volume(core);
    notify(core, CORE_DIRTY_VOLUME);
}

void core_adjust_volume(PlayerCore *core, int dir) {
    if (!core) return;
    int step = volume_state_step();
    core_set_volume(core, core->volume + dir * step);
}

void core_halve_volume(PlayerCore *core) {
    if (!core) return;
    int old = core->volume;
    int v = (old + 1) / 2;
    if (v >= old) return;
    LOG_I("volume", "high gain on: halved %d -> %d\n", old, v);
    core_set_volume(core, v);
}

/* Headphone jack policy (ADR-0065).  The kernel codec driver already debounces
 * and classifies the plug; this only turns the unplug edge into "pause where
 * the listener was".  External outputs must survive: pulling the 3.5 mm plug
 * while a USB DAC or an A2DP peer owns the stream is not a playback loss.
 * Re-plugging is deliberately silent: the user presses play when ready. */
void core_set_mix_fader(PlayerCore *core, int source, int gain_q20) {
    audio_mix_fader_set(source, gain_q20);
    /* The external fader *is* the phone's AVRCP level in mix mode; without this
     * push the 2 s readback silently reverted the drag (2026-11-26 review
     * P1-02). */
    if (core && source == MIX_SRC_EXTERNAL && audio_sink_mode()) {
        core->sink_volume_set_at = core_now_ms();
        bt_backend_sink_set_avrcp_level(volume_fader_q20_to_avrcp(gain_q20));
    }
}

void core_pause_for_external(PlayerCore *core) {
    /* Local playback may still hold hw:0,0 even when "paused": stop it and
     * join the writer so a USB DAC / BT receiver bridge can own the DAC. */
    audio_stop();
    if (!core) return;
    if (core->playback.playing) {
        core->playback.playing = 0;
        notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS);
    }
}

void core_set_headphone(PlayerCore *core, int state) {
    if (!core) return;
    int prev = core->headphone;
    core->headphone = state;
    if (state < 0) return;
    if (prev < 0 || prev == state) return;

    if (state == JACK_STATE_PLUGGED) {
        LOG_I("audio", "headphone plugged\n");
        return;
    }

    LOG_I("audio", "headphone unplugged\n");
    int external = audio_external_output_active();
    int bt = core->bt_output[0] != 0 || core->airplay_output[0] != 0 ||
             strstr(audio_pcm_device(), "bluealsa") != NULL ||
             strncmp(audio_pcm_device(), "airplay:", 8) == 0;
    int playing = core->playback.playing || audio_playing();
    if (!audio_policy_pause_on_unplug(external, bt, playing)) {
        if (external)
            LOG_I("audio", "headphone: external output active, keep playing\n");
        else if (bt)
            LOG_I("audio", "headphone: bluetooth output active, keep playing\n");
        return;
    }
    int pos = (int)(audio_position_seconds() + 0.5);
    if (pos >= 0) {
        if (core->playback.duration > 0 && pos > core->playback.duration)
            pos = core->playback.duration;
        core->playback.elapsed = pos;
    }
    core->playback.playing = 0;
    if (audio_active()) audio_pause();
    LOG_I("audio", "headphone unplugged: paused at %ds\n",
          core->playback.elapsed);
    notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_PROGRESS);
    session_save(core);
    toast(core, "@i18n:ROUTE_JACK_UNPLUG");
}

void core_set_bt_output(PlayerCore *core, const char *address, int sample_rate) {
    if (!core) return;
    const char *want = address ? address : "";
    if (!strcmp(core->bt_output, want)) return;

    /* An external mode (USB DAC or Bluetooth receiver) owns the shared route
     * and audio.c's PCM is stopped.  Do not fight it; a later poll retries
     * once the mode ends. */
    if (audio_external_output_active()) {
        LOG_I("audio", "route: external mode owns the output, defer BT=%s\n",
              want[0] ? want : "off");
        return;
    }

    /* Exclusive remote outputs: do not stomp an active AirPlay Sender route. */
    if (want[0] && core->airplay_output[0]) {
        LOG_I("audio", "route: AirPlay Sender owns the output, defer BT=%s\n", want);
        return;
    }

    /* A new peer: wait for its AVRCP volume and adopt it.  The final
     * core_apply_volume() below must not push the local level first. */
    core->bt_volume_adopt = want[0] ? 1 : 0;
    core->bt_volume_candidate = -1;
    core->bt_volume_candidate_ms = 0;
    core->bt_volume_set_at = 0;

    char dev[128];
    if (want[0])
        snprintf(dev, sizeof(dev), "bluealsa:DEV=%s,PROFILE=a2dp", want);
    else
        snprintf(dev, sizeof(dev), "hw:0,0");

    /* --bt-play selects the BlueALSA PCM before the UI is created; do not
     * stop/restart that stream just to record the route. */
    if (!strcmp(audio_pcm_device(), dev)) {
        snprintf(core->bt_output, sizeof(core->bt_output), "%s", want);
        if (want[0]) audio_set_bt_rate(sample_rate);
        return;
    }

    char path[sizeof(core->meta.audio_file)];
    path[0] = 0;
    if (audio_current_path(path, sizeof(path)) != 0 || !path[0])
        snprintf(path, sizeof(path), "%s", core->meta.audio_file);

    int was_bt = core->bt_output[0] != 0;
    int was_playing = core->playback.playing;
    int stream = audio_active();
    int paused = stream && audio_paused();
    int at_end = core->playback.duration > 0 &&
                 core->playback.elapsed >= core->playback.duration;
    int disconnect = was_bt && !want[0];
    int link_lost = disconnect && audio_output_error();

    /* A2DP disconnect: pause on the current track.  Start the local PCM in
     * the paused state at the same position so Play resumes there instead of
     * the next track or the beginning. */
    if (disconnect) {
        core->playback.playing = 0;
        paused = 1;
    }
    int resume = path[0] && !at_end && (disconnect || stream || was_playing);
    double pos = stream ? audio_position_seconds() : (double)core->playback.elapsed;
    if (pos < 0) pos = 0;

    LOG_I("audio", "route %s -> %s (resume=%d paused=%d pos=%.1f "
                   "disconnect=%d link_lost=%d)\n",
          core->bt_output[0] ? core->bt_output : "local",
          want[0] ? want : "local", resume, paused, pos, disconnect, link_lost);

    audio_stop();
    if (want[0]) audio_set_bt_rate(sample_rate);
    else audio_set_bt_rate(0);
    if (audio_set_pcm_device(dev) != 0) {
        LOG_I("audio", "route: cannot select %s\n", dev);
        audio_set_pcm_device("hw:0,0");
        core->bt_output[0] = 0;
        toast(core, "@i18n:ROUTE_SWITCH_ERR");
        return;
    }
    snprintf(core->bt_output, sizeof(core->bt_output), "%s", want);

    if (resume) {
        int rc = paused ? audio_start_at_paused(path, pos)
                        : audio_start_at(path, pos);
        if (rc != 0) {
            LOG_I("audio", "route: cannot start %s on %s\n", path, dev);
            audio_stop();
            /* A failed A2DP open must not leave the player silent: restore the
             * internal DAC and the previous position, then report it. */
            audio_set_pcm_device("hw:0,0");
            core->bt_output[0] = 0;
            rc = paused ? audio_start_at_paused(path, pos)
                        : audio_start_at(path, pos);
            if (rc == 0) {
                core_queue_arm_engine(core);
            } else {
                core->playback.playing = 0;
            }
            toast(core, want[0] ? "@i18n:ROUTE_BT_FALLBACK"
                                : "@i18n:ROUTE_LOCAL_RESTORE_ERR");
        } else {
            core_queue_arm_engine(core);
        }
    }
    if (disconnect && path[0]) {
        core->playback.elapsed = (int)(pos + 0.5);
        if (core->playback.duration > 0 &&
            core->playback.elapsed > core->playback.duration)
            core->playback.elapsed = core->playback.duration;
        notify(core, CORE_DIRTY_PROGRESS);
        toast(core, link_lost ? "@i18n:ROUTE_BT_LOST" : "@i18n:ROUTE_BT_DISC");
    }
    /* Also sync the headset volume when the route changes while stopped:
     * the next play must not start at the old AVRCP level. */
    core_apply_volume(core);
    notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_STATUS | CORE_DIRTY_VOLUME);
}

void core_set_airplay_output(PlayerCore *core, const char *peer_id,
                             int sample_rate) {
    if (!core) return;
    const char *want = peer_id ? peer_id : "";
    if (!strcmp(core->airplay_output, want)) return;

    if (audio_external_output_active()) {
        LOG_I("audio", "route: external mode owns output, defer AirPlay=%s\n",
              want[0] ? want : "off");
        return;
    }

    /* Mutually exclusive with BT A2DP source (ADR-0102 D7). */
    if (want[0] && core->bt_output[0]) {
        core->bt_output[0] = 0;
    }

    char dev[128];
    if (want[0])
        snprintf(dev, sizeof(dev), "airplay:%s", want);
    else
        snprintf(dev, sizeof(dev), "hw:0,0");

    char path[sizeof(core->meta.audio_file)];
    path[0] = 0;
    if (audio_current_path(path, sizeof(path)) != 0 || !path[0])
        snprintf(path, sizeof(path), "%s", core->meta.audio_file);

    int was_ap = core->airplay_output[0] != 0;
    int was_playing = core->playback.playing;
    int stream = audio_active();
    int paused = stream && audio_paused();
    int at_end = core->playback.duration > 0 &&
                 core->playback.elapsed >= core->playback.duration;
    int disconnect = was_ap && !want[0];
    int link_lost = disconnect && audio_output_error();

    if (disconnect) {
        core->playback.playing = 0;
        paused = 1;
    }
    int resume = path[0] && !at_end && (disconnect || stream || was_playing);
    double pos = stream ? audio_position_seconds() : (double)core->playback.elapsed;
    if (pos < 0) pos = 0;

    LOG_I("audio", "airplay route %s -> %s (resume=%d paused=%d pos=%.1f "
                   "disconnect=%d link_lost=%d)\n",
          core->airplay_output[0] ? core->airplay_output : "local",
          want[0] ? want : "local", resume, paused, pos, disconnect, link_lost);

    audio_stop();
    audio_set_bt_rate(want[0] ? (sample_rate > 0 ? sample_rate : 44100) : 0);
    if (audio_set_pcm_device(dev) != 0) {
        LOG_I("audio", "airplay route: cannot select %s\n", dev);
        audio_set_pcm_device("hw:0,0");
        core->airplay_output[0] = 0;
        toast(core, "@i18n:ROUTE_AP_SWITCH_ERR");
        return;
    }
    snprintf(core->airplay_output, sizeof(core->airplay_output), "%s", want);

    if (resume) {
        int rc = paused ? audio_start_at_paused(path, pos)
                        : audio_start_at(path, pos);
        if (rc != 0) {
            LOG_I("audio", "airplay route: cannot start %s on %s\n", path, dev);
            audio_stop();
            audio_set_bt_rate(0);
            audio_set_pcm_device("hw:0,0");
            core->airplay_output[0] = 0;
            rc = paused ? audio_start_at_paused(path, pos)
                        : audio_start_at(path, pos);
            if (rc == 0) core_queue_arm_engine(core);
            else core->playback.playing = 0;
            toast(core, want[0] ? "@i18n:ROUTE_AP_FALLBACK"
                                : "@i18n:ROUTE_LOCAL_RESTORE_ERR");
        } else {
            core_queue_arm_engine(core);
        }
    }
    if (disconnect && path[0]) {
        core->playback.elapsed = (int)(pos + 0.5);
        if (core->playback.duration > 0 &&
            core->playback.elapsed > core->playback.duration)
            core->playback.elapsed = core->playback.duration;
        notify(core, CORE_DIRTY_PROGRESS);
        toast(core, link_lost ? "@i18n:ROUTE_AP_LOST" : "@i18n:ROUTE_AP_DISC");
    }
    core_apply_volume(core);
    notify(core, CORE_DIRTY_PLAY | CORE_DIRTY_STATUS | CORE_DIRTY_VOLUME);
}

void core_sink_volume_push(PlayerCore *core) {
    if (!core) return;
    core->sink_volume_set_at = core_now_ms();
    /* Mixing: the phone follows the *external source fader*, not the shared
     * DAC master volume (ADR-0092 D2.1). */
    if (mix_is_open()) {
        /* The fader already lives on the AVRCP axis; converting it to 0..120
         * first lost a step on every round trip (P1-02). */
        bt_backend_sink_set_avrcp_level(
            volume_fader_q20_to_avrcp(audio_settings_mix_fader(MIX_SRC_EXTERNAL)));
        return;
    }
    bt_backend_sink_set_volume(core->volume);
}

/* Exclusive receiver mode: AVRCP and the local volume are one value, so the
 * shared UI volume (and the DAC table) follows the phone (ADR-0086).
 * Mix mode (`Local + BT Sink`): the phone only owns the external source, so it
 * moves MIX_SRC_EXTERNAL and must never touch the master volume - otherwise a
 * phone slider would silently rewrite the loudness of local playback
 * (2026-11-24 review AUD-05 / ADR-0092 D2.1). */
void core_sync_sink_volume(PlayerCore *core, int level) {
    if (!core) return;
    if (!audio_sink_mode()) return;
    if (level < 0) level = 0;
    if (level > 127) level = 127;
    uint32_t now = core_now_ms();
    int suppressed = (uint32_t)(now - core->sink_volume_set_at) < 3000;
    switch (audio_policy_sink_avrcp_rx(mix_is_open(), suppressed)) {
    case AUDIO_SINK_RX_IGNORE:
        return;
    case AUDIO_SINK_RX_EXTERNAL_FADER: {
        int q20 = volume_fader_avrcp_to_q20(level);
        if (q20 == audio_settings_mix_fader(MIX_SRC_EXTERNAL)) return;
        /* This is a readback, not our own write: do not arm the suppression
         * window or the next phone button press is ignored for 3 s (P1-02). */
        audio_mix_fader_set(MIX_SRC_EXTERNAL, q20);
        /* Keep an open volume popup in step with the phone (F-04). */
        notify(core, CORE_DIRTY_VOLUME);
        LOG_I("volume", "sink readback -> external fader level=%d q20=%d\n",
              level, q20);
        return;
    }
    case AUDIO_SINK_RX_MASTER_VOLUME:
        break;
    }

    int volume = (level * 120 + 63) / 127;
    if (volume == core->volume) return;
    core->volume = volume;
    audio_set_volume(core->volume);
    volume_state_note(core->volume);
    notify(core, CORE_DIRTY_VOLUME);
    LOG_I("volume", "sink readback=%d level=%d\n", core->volume, level);
}

void core_note_bt_connected(PlayerCore *core) {
    if (!core) return;
    core->bt_volume_adopt = 1;
    core->bt_volume_candidate = -1;
    core->bt_volume_candidate_ms = 0;
    core->bt_volume_set_at = 0;
}

void core_sync_bt_volume(PlayerCore *core, int level) {
    if (!core) return;
    int bt_volume = audio_external_output_active()
                        ? audio_external_output_is_bt()
                        : core->bt_output[0] != 0;
    if (!bt_volume) return;
    if (level < 0) level = 0;
    if (level > 127) level = 127;
    uint32_t now = core_now_ms();
    if ((uint32_t)(now - core->bt_volume_set_at) < 3000) return;

    /* BlueZ exposes 127 before the peer's real AVRCP volume arrives; adopting
     * that first sample made the status bar jump to 120 for a moment.  Only
     * take a level that stayed stable for ~300 ms. */
    if (core->bt_volume_adopt && (level == 127 || level == 0)) {
        /* 127 is BlueZ's pre-AVRCP default and 0 can be a transient mute. */
        if (level != core->bt_volume_candidate) {
            core->bt_volume_candidate = level;
            core->bt_volume_candidate_ms = now;
            return;
        }
        if ((uint32_t)(now - core->bt_volume_candidate_ms) < 300) return;
    }

    int volume = (level * 120 + 63) / 127;
    core->bt_volume_adopt = 0;   /* peer volume is now the baseline */
    if (volume == core->volume) return;
    core->volume = volume;
    audio_set_volume(core->volume);
    volume_state_note(core->volume);
    notify(core, CORE_DIRTY_VOLUME);
    LOG_I("volume", "bt readback=%d level=%d\n", core->volume, level);
}
