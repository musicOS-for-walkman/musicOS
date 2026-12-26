/* audio/audio_policy.c - see audio_policy.h. */
#include "daemon/audio/audio_policy.h"

#include <math.h>

#define POLICY_UNITY_Q20 (1 << 20)
/* The DAC table is ~0.5 dB per raw step (see audio/volume.c). */
#define POLICY_DB_PER_RAW_STEP 0.5

int audio_policy_clamp_raw(int raw) {
    if (raw < AUDIO_POLICY_RAW_MIN) return AUDIO_POLICY_RAW_MIN;
    if (raw > AUDIO_POLICY_RAW_MAX) return AUDIO_POLICY_RAW_MAX;
    return raw;
}

double audio_policy_eq_trim_applied(double want_db, int volume) {
    if (!isfinite(want_db) || want_db <= 0.0) return 0.0;
    int room = AUDIO_POLICY_RAW_MAX - audio_policy_clamp_raw(volume);
    if (room < 0) room = 0;
    double max_db = (double)room * POLICY_DB_PER_RAW_STEP;
    return want_db < max_db ? want_db : max_db;
}

int audio_policy_is_48k_family(int rate) {
    /* 44.1 kHz family -> 176.4 kHz tone clock; 48 kHz family -> 192 kHz.
     * Everything that is not a multiple of 48000 belongs to the 44.1 family,
     * including 88.2/176.4 kHz. */
    if (rate <= 0) return 0;
    return rate % 48000 == 0 ? 1 : 0;
}

static int gain_db_to_q20(double db) {
    if (!isfinite(db) || db >= 0.0) return POLICY_UNITY_Q20;
    if (db < -96.0) db = -96.0;
    int q = (int)llround(pow(10.0, db / 20.0) * (double)POLICY_UNITY_Q20);
    if (q < 1) q = 1;
    if (q > POLICY_UNITY_Q20) q = POLICY_UNITY_Q20;
    return q;
}

static int clamp_q20(int q) {
    if (q < 1) return 1;
    if (q > POLICY_UNITY_Q20) return POLICY_UNITY_Q20;
    return q;
}

int audio_policy_resolve(const AudioPolicyInput *in, AudioPolicyPlan *out) {
    if (!in || !out) return -1;

    int volume = audio_policy_clamp_raw(in->volume);
    /* Exclusive receiver mode moves the whole level over AVRCP: the codec's
     * tone table still applies the EQ, but the DAC table gets no offset. */
    int eq = (in->sink_mode && !in->mix_open) ? 0 : in->eq_trim_steps;

    out->mix = in->mix_open ? 1 : 0;
    out->cal_override = in->cal_raw >= 0 ? 1 : 0;
    out->dac_raw = out->cal_override ? audio_policy_clamp_raw(in->cal_raw)
                                     : audio_policy_clamp_raw(volume);
    out->dac_trim_steps = eq;
    out->track_gain_q20 = POLICY_UNITY_Q20;
    out->local_source_q20 = clamp_q20(in->local_fader_q20);
    out->ext_source_q20 = clamp_q20(in->ext_fader_q20);

    /* Where the track trim lives (D5 ownership, ADR-0087):
     *
     *   hardware DAC table -> raw steps subtracted from the table index, so
     *     the writer keeps unity and the trim is audible but invisible to the
     *     PCM tap;
     *   software volume or a mix session -> a PCM multiplier, because the
     *     shared table cannot carry one source's gain.
     *
     * The table trim is always "EQ compensation minus the track trim"; only
     * the second term moves between the branches.  The steps are clamped to
     * the room above zero so the index never goes negative (AUD-04: the clamp
     * must be re-derived on every solve, never cached). */
    int steps = 0;
    if (in->hw_volume && !in->mix_open) {
        /* Room above zero, using the sink-aware EQ offset so the resulting
         * index can never go negative (the backend used to clamp it). */
        int room = volume + eq;
        if (in->cal_steps >= 0) steps = in->cal_steps;
        else if (isfinite(in->track_gain_db))
            steps = (int)lround(-in->track_gain_db / POLICY_DB_PER_RAW_STEP);
        if (steps < 0) steps = 0;
        if (steps > room) steps = room;
        if (steps > AUDIO_POLICY_MAX_TRIM_STEPS) steps = AUDIO_POLICY_MAX_TRIM_STEPS;
        out->track_gain_q20 = POLICY_UNITY_Q20;
    } else {
        out->track_gain_q20 = gain_db_to_q20(in->track_gain_db);
    }
    /* An external stream has no "current track": it must not inherit the
     * local engine's compensation (ADR-0087). */
    if (steps && !in->external) out->dac_trim_steps = eq - steps;

    /* Keep the resulting table index inside the axis.  A positive trim is the
     * EQ compensation, which fits only as far as the axis reaches above the
     * user volume; the requested value stays stored so lowering the volume
     * restores the full compensation (P2-01). */
    if (out->dac_trim_steps > 0) {
        int room = AUDIO_POLICY_RAW_MAX - out->dac_raw;
        if (room < 0) room = 0;
        if (out->dac_trim_steps > room) out->dac_trim_steps = room;
    }
    if (-out->dac_trim_steps > out->dac_raw)
        out->dac_trim_steps = -out->dac_raw;

    /* The calibration tool writes the raw table index verbatim: a trim would
     * silently shift the very step it is measuring (ADR-0083). */
    if (out->cal_override) out->dac_trim_steps = 0;

    /* Mixer-side external source: route headroom x fader.  The local source
     * only carries its fader; its track trim is already in track_gain_q20.
     * Outside a mix session the local engine feeds the DAC directly, so its
     * source gain does not exist. */
    int ext = (int)llround((double)clamp_q20(in->ext_fader_q20) *
                           (double)clamp_q20(in->ext_trim_q20) /
                           (double)POLICY_UNITY_Q20);
    out->ext_source_q20 = clamp_q20(ext);
    if (!in->mix_open) out->local_source_q20 = POLICY_UNITY_Q20;
    return 0;
}

/* ---- routing / event decisions (ADR-0092 D2) ---------------------------- */

AudioVolumeRoutePlan audio_policy_volume_route(const AudioVolumeRouteInput *in) {
    AudioVolumeRoutePlan plan = {0, 0, 0};
    if (!in) return plan;
    /* While an external stream owns the output, the UI's remembered A2DP peer
     * is not authoritative: the bridge's live route decides (it can be a USB
     * DAC with no BT at all, or a peer that vanished).  Otherwise an active
     * A2DP source route is the remembered peer. */
    plan.push_bt_source_avrcp =
        (in->external_active ? in->external_is_bt : in->bt_source_connected)
            ? 1 : 0;
    /* Exclusive receiver mode: AVRCP and the local volume are one value.  In a
     * mix session the phone follows its own external fader, so the master must
     * not be pushed (P1-02). */
    plan.push_bt_sink_avrcp = (in->sink_mode && !in->mix_open) ? 1 : 0;
    plan.push_airplay_volume =
        (!in->external_active && !in->mix_open && in->airplay_source_connected)
            ? 1 : 0;
    return plan;
}

AudioSinkRxAction audio_policy_sink_avrcp_rx(int mix_open, int suppressed) {
    /* Mix mode: the phone only owns the external source, so its readback is
     * never swallowed by the window that guards our own master write.  The
     * caller compares against the fader before writing, which is what stops a
     * feedback loop here. */
    if (mix_open) return AUDIO_SINK_RX_EXTERNAL_FADER;
    if (suppressed) return AUDIO_SINK_RX_IGNORE;
    return AUDIO_SINK_RX_MASTER_VOLUME;
}

int audio_policy_pause_on_unplug(int external_active, int bt_active,
                                 int playing) {
    if (!playing) return 0;
    /* Pulling the 3.5/4.4 mm plug says nothing about a stream the jack does
     * not carry. */
    if (external_active) return 0;
    if (bt_active) return 0;
    return 1;
}

AudioEqGateAction audio_policy_eq_gate(int mix_open, int external_active,
                                       int local_playing) {
    /* One tone table, several owners: a session that owns its own PCM cannot
     * be quieted by pausing the local engine, so the write defers. */
    if (mix_open || external_active) return AUDIO_EQ_GATE_DEFER;
    if (local_playing) return AUDIO_EQ_GATE_PAUSE_THEN_WRITE;
    return AUDIO_EQ_GATE_DIRECT;
}
