/* audio_policy_test.c - exhaustive assertions for the pure level solver.
 *
 *   make audio-policy-test
 *
 * The matrix is small enough to enumerate: the five routing axes, five volume
 * points and five loudness trims, with an invariant check on every cell plus
 * the specific regressions the 2026-11-24 review found (trim clamping, AVRCP
 * taking over the master volume, the 48 kHz clock family never being chosen).
 */
#include "daemon/audio/audio_policy.h"

#include <math.h>
#include <stdio.h>

static int g_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

#define UNITY (1 << 20)

static int q20_from_db(double db) {
    int q = (int)llround(pow(10.0, db / 20.0) * (double)UNITY);
    if (q < 1) q = 1;
    return q;
}

/* Build a default input for one cell of the matrix. */
static AudioPolicyInput cell(int hw, int mix, int sink, int ext, int cal,
                             int volume, double gain_db) {
    AudioPolicyInput in = {0};
    in.volume = volume;
    in.eq_trim_steps = 3;
    in.track_gain_db = gain_db;
    in.cal_raw = cal ? 77 : -1;
    in.local_fader_q20 = UNITY / 2;
    in.ext_fader_q20 = UNITY / 2;
    in.ext_trim_q20 = UNITY;
    in.hw_volume = hw;
    in.mix_open = mix;
    in.sink_mode = sink;
    in.external = ext;
    in.cal_steps = -1;
    return in;
}

static void check_matrix(void) {
    const int volumes[] = {0, 20, 60, 100, 120};
    const double gains[] = {0.0, -3.0, -13.0, -30.0, -60.0};
    for (int hw = 0; hw <= 1; hw++)
    for (int mix = 0; mix <= 1; mix++)
    for (int sink = 0; sink <= 1; sink++)
    for (int ext = 0; ext <= 1; ext++)
    for (int cal = 0; cal <= 1; cal++)
    for (unsigned vi = 0; vi < sizeof(volumes) / sizeof(volumes[0]); vi++)
    for (unsigned gi = 0; gi < sizeof(gains) / sizeof(gains[0]); gi++) {
        AudioPolicyInput in = cell(hw, mix, sink, ext, cal, volumes[vi],
                                   gains[gi]);
        AudioPolicyPlan p = {0};
        CHECK(audio_policy_resolve(&in, &p) == 0);

        /* The DAC index is always inside the axis, and the calibration tool
         * always wins it. */
        CHECK(p.dac_raw >= AUDIO_POLICY_RAW_MIN);
        CHECK(p.dac_raw <= AUDIO_POLICY_RAW_MAX);
        CHECK(p.cal_override == cal);
        CHECK(p.dac_raw == (cal ? 77 : volumes[vi]));

        /* Hardware path: the DAC table carries the track trim, so the PCM
         * multiplier stays at unity; the table trim is the EQ offset minus
         * the track steps, and the resulting index never goes negative. */
        int eq = (sink && !mix) ? 0 : in.eq_trim_steps;
        if (hw && !mix) {
            CHECK(p.track_gain_q20 == UNITY);
            CHECK(p.dac_trim_steps <= eq);
            CHECK(p.dac_trim_steps >= eq - (volumes[vi] + in.eq_trim_steps));
            if (cal)
                CHECK(p.dac_trim_steps == 0);
            else
                CHECK(volumes[vi] + p.dac_trim_steps >= 0);
            /* No local track: the trim is the EQ offset, clamped to the axis. */
            if (ext) {
                int want = eq;
                int room = AUDIO_POLICY_RAW_MAX - volumes[vi];
                if (want > room) want = room;
                if (cal) want = 0;   /* calibration writes the index verbatim */
                CHECK(p.dac_trim_steps == want);
            }
        } else {
            /* Software/mix path: the trim is the PCM multiplier. */
            CHECK(p.track_gain_q20 == q20_from_db(gains[gi]));
            CHECK(p.track_gain_q20 >= 1 && p.track_gain_q20 <= UNITY);
        }

        /* Software/mix path: the table carries only the EQ offset (clamped to
         * the axis) - the track trim is already in the PCM multiplier. */
        if (!hw || mix) {
            int want = eq;
            int room = AUDIO_POLICY_RAW_MAX - volumes[vi];
            if (room < 0) room = 0;
            if (want > room) want = room;
            /* The calibration override writes the index verbatim. */
            if (cal) want = 0;
            CHECK(p.dac_trim_steps == want);
        }

        /* Mixer gains only exist in a session. */
        if (mix) {
            CHECK(p.local_source_q20 == UNITY / 2);
            CHECK(p.ext_source_q20 == UNITY / 2);   /* ext trim is unity */
        } else {
            CHECK(p.local_source_q20 == UNITY);
        }
        CHECK(p.mix == mix);
    }
}

/* AUD-04: the trim used to be clamped to the raw budget of the volume at the
 * time it ran, so lowering the volume once and raising it again left the trim
 * stuck at the low-volume value.  Recomputing from the new volume must restore
 * the full compensation. */
static void check_trim_recovers(void) {
    AudioPolicyInput quiet = cell(1, 0, 0, 0, 0, 5, -13.0);
    AudioPolicyPlan q = {0};
    CHECK(audio_policy_resolve(&quiet, &q) == 0);
    /* 5 raw steps of room: the 26-step trim is clamped to the budget, so the
     * table index lands exactly on 0 instead of going negative. */
    CHECK(q.dac_trim_steps == 3 - 8);
    CHECK(5 + q.dac_trim_steps == 0);

    AudioPolicyInput loud = cell(1, 0, 0, 0, 0, 100, -13.0);
    AudioPolicyPlan l = {0};
    CHECK(audio_policy_resolve(&loud, &l) == 0);
    CHECK(l.dac_trim_steps == 3 - 26);      /* full compensation again */
    CHECK(l.dac_trim_steps < q.dac_trim_steps);
}

/* Monotonicity: as the volume rises the trim may only grow in magnitude (up
 * to the full compensation) and the effective DAC index never falls. */
static void check_monotonic(void) {
    int prev_trim = 0;
    int prev_index = -1;
    for (int v = 0; v <= AUDIO_POLICY_RAW_MAX; v++) {
        AudioPolicyInput in = cell(1, 0, 0, 0, 0, v, -20.0);
        AudioPolicyPlan p = {0};
        CHECK(audio_policy_resolve(&in, &p) == 0);
        CHECK(p.dac_trim_steps <= prev_trim);
        CHECK(p.dac_trim_steps >= -AUDIO_POLICY_MAX_TRIM_STEPS);
        CHECK(v + p.dac_trim_steps >= prev_index);
        CHECK(v + p.dac_trim_steps >= 0);
        prev_trim = p.dac_trim_steps;
        prev_index = v + p.dac_trim_steps;
    }
}

static void check_family(void) {
    CHECK(audio_policy_is_48k_family(48000) == 1);
    CHECK(audio_policy_is_48k_family(96000) == 1);
    CHECK(audio_policy_is_48k_family(192000) == 1);
    CHECK(audio_policy_is_48k_family(44100) == 0);
    CHECK(audio_policy_is_48k_family(88200) == 0);
    CHECK(audio_policy_is_48k_family(176400) == 0);
    CHECK(audio_policy_is_48k_family(0) == 0);
    CHECK(audio_policy_is_48k_family(-1) == 0);
}

/* The calibration table's step count is passed through untouched (only the
 * budget clamp applies), so the persisted curve keeps working. */
static void check_cal_steps(void) {
    AudioPolicyInput in = cell(1, 0, 0, 0, 0, 60, -13.0);
    in.cal_steps = 9;
    AudioPolicyPlan p = {0};
    CHECK(audio_policy_resolve(&in, &p) == 0);
    CHECK(p.dac_trim_steps == 3 - 9);

    in.volume = 4;
    in.cal_steps = 9;                     /* more than the budget allows */
    CHECK(audio_policy_resolve(&in, &p) == 0);
    CHECK(p.dac_trim_steps == 3 - 7);
}

/* P2-01: the EQ compensation used to be clamped to the volume at call time and
 * written back, so a track measured at volume 115 permanently lost most of it.
 * The requested value is stored and only the applied amount is budgeted. */
static void check_eq_trim_budget(void) {
    /* 8 dB is 16 raw steps; at volume 115 only 5 fit. */
    CHECK(fabs(audio_policy_eq_trim_applied(8.0, 115) - 2.5) < 1e-9);
    /* At volume 60 all 8 dB fit. */
    CHECK(fabs(audio_policy_eq_trim_applied(8.0, 60) - 8.0) < 1e-9);
    /* Zero / negative requests apply nothing. */
    CHECK(audio_policy_eq_trim_applied(0.0, 60) == 0.0);
    CHECK(audio_policy_eq_trim_applied(-3.0, 60) == 0.0);

    /* The solver refuses to push the index past the top of the axis. */
    AudioPolicyInput in = cell(0, 0, 0, 0, 0, 115, 0.0);
    in.eq_trim_steps = 16;
    AudioPolicyPlan p = {0};
    CHECK(audio_policy_resolve(&in, &p) == 0);
    CHECK(115 + p.dac_trim_steps == AUDIO_POLICY_RAW_MAX);

    /* ... and the moment the volume drops, the same request fits fully. */
    in.volume = 60;
    CHECK(audio_policy_resolve(&in, &p) == 0);
    CHECK(p.dac_trim_steps == 16);
}

/* ---- routing / event decisions (ADR-0092 D2) ---------------------------
 *
 * These are the four decisions that used to be re-derived by hand in ui.c and
 * eq_service.c.  Each one is a boolean vector, so the whole truth table is
 * enumerated here rather than sampled.
 */
static void check_volume_route(void) {
    for (int ext = 0; ext <= 1; ext++)
    for (int ext_bt = 0; ext_bt <= 1; ext_bt++)
    for (int src = 0; src <= 1; src++)
    for (int sink = 0; sink <= 1; sink++)
    for (int mix = 0; mix <= 1; mix++) {
        AudioVolumeRouteInput in = {
            .external_active = ext,
            .external_is_bt = ext_bt,
            .bt_source_connected = src,
            .sink_mode = sink,
            .mix_open = mix,
        };
        AudioVolumeRoutePlan p = audio_policy_volume_route(&in);
        /* The live bridge route wins while an external stream owns the
         * output; otherwise the remembered A2DP peer decides. */
        CHECK(p.push_bt_source_avrcp == (ext ? ext_bt : src));
        /* Receiver mode forwards the master only outside a mix session. */
        CHECK(p.push_bt_sink_avrcp == (sink && !mix));
        /* A mix session never turns a source push on or off by itself. */
        AudioVolumeRouteInput no_mix = in;
        no_mix.mix_open = 0;
        AudioVolumeRoutePlan q = audio_policy_volume_route(&no_mix);
        CHECK(q.push_bt_source_avrcp == p.push_bt_source_avrcp);
    }
    AudioVolumeRoutePlan none = audio_policy_volume_route(NULL);
    CHECK(none.push_bt_source_avrcp == 0 && none.push_bt_sink_avrcp == 0);
}

static void check_sink_rx(void) {
    for (int mix = 0; mix <= 1; mix++)
    for (int suppressed = 0; suppressed <= 1; suppressed++) {
        AudioSinkRxAction a = audio_policy_sink_avrcp_rx(mix, suppressed);
        if (mix) {
            /* P1-02: a mix readback moves the external fader and is never
             * swallowed by the master-suppression window. */
            CHECK(a == AUDIO_SINK_RX_EXTERNAL_FADER);
        } else if (suppressed) {
            CHECK(a == AUDIO_SINK_RX_IGNORE);
        } else {
            CHECK(a == AUDIO_SINK_RX_MASTER_VOLUME);
        }
    }
    /* Spelled out, because the mix/suppressed cell is the one that regressed. */
    CHECK(audio_policy_sink_avrcp_rx(1, 1) == AUDIO_SINK_RX_EXTERNAL_FADER);
    CHECK(audio_policy_sink_avrcp_rx(1, 0) == AUDIO_SINK_RX_EXTERNAL_FADER);
    CHECK(audio_policy_sink_avrcp_rx(0, 1) == AUDIO_SINK_RX_IGNORE);
    CHECK(audio_policy_sink_avrcp_rx(0, 0) == AUDIO_SINK_RX_MASTER_VOLUME);
}

static void check_unplug(void) {
    for (int ext = 0; ext <= 1; ext++)
    for (int bt = 0; bt <= 1; bt++)
    for (int playing = 0; playing <= 1; playing++) {
        int pause = audio_policy_pause_on_unplug(ext, bt, playing);
        CHECK(pause == (playing && !ext && !bt));
        /* A USB DAC (external, not BT) and an A2DP output both keep playing. */
        if (ext || bt) CHECK(pause == 0);
        if (!playing) CHECK(pause == 0);
    }
}

static void check_eq_gate(void) {
    for (int mix = 0; mix <= 1; mix++)
    for (int ext = 0; ext <= 1; ext++)
    for (int playing = 0; playing <= 1; playing++) {
        AudioEqGateAction a = audio_policy_eq_gate(mix, ext, playing);
        if (mix || ext) {
            CHECK(a == AUDIO_EQ_GATE_DEFER);
        } else if (playing) {
            CHECK(a == AUDIO_EQ_GATE_PAUSE_THEN_WRITE);
        } else {
            CHECK(a == AUDIO_EQ_GATE_DIRECT);
        }
    }
    /* The eight cells in full: no external source can be "paused then
     * written" and no idle local engine is ever paused. */
    CHECK(audio_policy_eq_gate(0, 0, 0) == AUDIO_EQ_GATE_DIRECT);
    CHECK(audio_policy_eq_gate(0, 0, 1) == AUDIO_EQ_GATE_PAUSE_THEN_WRITE);
    CHECK(audio_policy_eq_gate(0, 1, 0) == AUDIO_EQ_GATE_DEFER);
    CHECK(audio_policy_eq_gate(0, 1, 1) == AUDIO_EQ_GATE_DEFER);
    CHECK(audio_policy_eq_gate(1, 0, 0) == AUDIO_EQ_GATE_DEFER);
    CHECK(audio_policy_eq_gate(1, 0, 1) == AUDIO_EQ_GATE_DEFER);
    CHECK(audio_policy_eq_gate(1, 1, 0) == AUDIO_EQ_GATE_DEFER);
    CHECK(audio_policy_eq_gate(1, 1, 1) == AUDIO_EQ_GATE_DEFER);
}

int main(void) {
    check_matrix();
    check_trim_recovers();
    check_monotonic();
    check_family();
    check_cal_steps();
    check_eq_trim_budget();
    check_volume_route();
    check_sink_rx();
    check_unplug();
    check_eq_gate();
    CHECK(audio_policy_resolve(NULL, NULL) == -1);
    if (g_fail) {
        printf("audio_policy_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("audio_policy_test: PASS\n");
    return 0;
}
