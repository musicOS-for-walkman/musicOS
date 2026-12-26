/* audio/audio_policy.h - the one place that decides every level.
 *
 * The routing matrix is a product of independent axes:
 *
 *   source  (local / USB DAC / BT sink / local+external mix)
 *   output  (3.5 SE / 4.4 BTL / BT source / software)
 *   gain    (low / high)
 *   EQ      (44.1 kHz / 48 kHz clock family, plus the auto-preamp trim)
 *   loudness(three route targets, calibration table vs Q20 PCM multiplier)
 *   volume  (local keys / three faders / AVRCP from either peer)
 *
 * Those axes used to be re-solved by hand in seven translation units, each
 * writing global state from its own callback.  Changing one combination
 * silently broke another (2026-11-24 review: AVRCP taking over the master
 * volume in mix mode, the trim staying clamped after the volume was raised,
 * the 48 kHz family never being selected).  audio_policy_resolve() takes the
 * whole input vector and returns the plan; it is pure - no locks, no I/O, no
 * globals - so every combination can be asserted on the host.
 *
 * The volume layer still owns the clamping/mutex/side effects; it only asks
 * this function what the numbers should be.
 */
#ifndef PLAYER_AUDIO_AUDIO_POLICY_H
#define PLAYER_AUDIO_AUDIO_POLICY_H

/* DAC table range, shared with the UI volume axis. */
#define AUDIO_POLICY_RAW_MIN 0
#define AUDIO_POLICY_RAW_MAX 120
/* Room the DAC table must leave for the loudness trim at the top of the axis. */
#define AUDIO_POLICY_MAX_TRIM_STEPS AUDIO_POLICY_RAW_MAX

typedef struct {
    /* --- user inputs --- */
    int volume;            /* 0..120, the raw DAC index the UI shows */
    int eq_trim_steps;     /* auto-preamp compensation, in DAC raw steps */
    double track_gain_db;  /* this track's loudness gain, <= 0 dB */
    int cal_raw;           /* >= 0: calibration owns the DAC index */
    int local_fader_q20;   /* D4 source fader, unity = 1<<20 */
    int ext_fader_q20;
    int ext_trim_q20;      /* external route headroom trim */

    /* --- routing state --- */
    int hw_volume;         /* 1 = the DAC table carries the level */
    int mix_open;          /* a mix session owns the output */
    int sink_mode;         /* exclusive A2DP sink (receiver) mode */
    int external;          /* the external stream is the one playing */

    /* --- calibration lookup, already resolved by the caller ---
     * volume_cal_trim_steps() reads a persisted table, so it stays out of the
     * pure function; pass its result (or < 0 when the route has no curve). */
    int cal_steps;
} AudioPolicyInput;

typedef struct {
    /* DAC table: raw index plus the trim subtracted from it.  dac_raw < 0
     * means the table is not used for this route. */
    int dac_raw;
    int dac_trim_steps;
    /* Writer-side PCM multiplier for the local track trim. */
    int track_gain_q20;
    /* Mixer-side per-source gain (mix session only; `mix` says whether they
     * apply). */
    int local_source_q20;
    int ext_source_q20;
    int mix;
    /* 1 = the calibration tool owns the DAC index: write dac_raw verbatim. */
    int cal_override;
} AudioPolicyPlan;

/* Resolve the plan.  Returns 0, or -1 for an invalid argument.  The output is
 * fully written on success, so a caller never merges with a stale plan. */
int audio_policy_resolve(const AudioPolicyInput *in, AudioPolicyPlan *out);

/* Clock family for an output rate: 1 = 48 kHz family (192 kHz tone clock),
 * 0 = 44.1 kHz family (176.4 kHz).  Pure and table-free so the audio layer
 * can call it from the rate-change path. */
int audio_policy_is_48k_family(int rate);

/* Clamp a raw DAC index to the supported axis. */
int audio_policy_clamp_raw(int raw);

/* How much of `want_db` of EQ compensation actually fits above `volume` raw
 * steps.  The requested value is what gets stored; this is only the applied
 * amount, recomputed whenever the volume changes (P2-01). */
double audio_policy_eq_trim_applied(double want_db, int volume);

/* ---------------------------------------------------------------------------
 * Routing / event decisions (ADR-0092 D2).
 *
 * The four functions below are the other half of the matrix: they do not
 * compute a level, they decide *where an event goes*.  Before them the same
 * boolean combinations were re-derived by hand in ui.c (volume push, phone
 * readback, jack unplug) and eq_service.c (tone-RAM write gate), so a change
 * in one place could silently disagree with another.  Like the solver they
 * take no locks, read no globals and perform no I/O.
 * ------------------------------------------------------------------------- */

/* Where a local volume change has to be forwarded (A2DP AVRCP / AirPlay). */
typedef struct {
    int external_active;       /* an external stream currently owns the output */
    int external_is_bt;        /* ... and that stream is the Bluetooth route */
    int bt_source_connected;   /* remembered A2DP source peer (UI state) */
    int airplay_source_connected; /* remembered AirPlay Sender peer */
    int sink_mode;             /* exclusive A2DP sink (receiver) mode */
    int mix_open;              /* local + external mix session is open */
} AudioVolumeRouteInput;

typedef struct {
    /* Push the level to the A2DP *source* peer (headphones/head unit). */
    int push_bt_source_avrcp;
    /* Push the level to the A2DP *sink* peer (phone in receiver mode). */
    int push_bt_sink_avrcp;
    /* Push the level to the AirPlay Sender peer (RTSP SET_PARAMETER volume). */
    int push_airplay_volume;
} AudioVolumeRoutePlan;

AudioVolumeRoutePlan audio_policy_volume_route(const AudioVolumeRouteInput *in);

/* What a volume readback from the phone (A2DP sink AVRCP) must move.
 *
 * `suppressed` is the 3 s window that ignores our own just-written value.
 * Mix mode always resolves to the external fader even inside that window: the
 * phone owns only the external source there, and the level compare in the
 * caller already prevents a write loop (P1-02). */
typedef enum {
    AUDIO_SINK_RX_IGNORE = 0,
    AUDIO_SINK_RX_EXTERNAL_FADER,
    AUDIO_SINK_RX_MASTER_VOLUME
} AudioSinkRxAction;

AudioSinkRxAction audio_policy_sink_avrcp_rx(int mix_open, int suppressed);

/* 1 when pulling the 3.5/4.4 mm plug has to pause local playback.  An external
 * stream (USB DAC or A2DP output) keeps playing: the jack is not what the
 * listener hears (ADR-0065). */
int audio_policy_pause_on_unplug(int external_active, int bt_active,
                                 int playing);

/* How a hardware EQ (tone RAM) write may proceed.  The table is shared by
 * every route, so a mix session or an exclusive external stream defers the
 * write instead of pausing something the gate does not own (AUD-03). */
typedef enum {
    AUDIO_EQ_GATE_DEFER = 0,
    AUDIO_EQ_GATE_PAUSE_THEN_WRITE,
    AUDIO_EQ_GATE_DIRECT
} AudioEqGateAction;

AudioEqGateAction audio_policy_eq_gate(int mix_open, int external_active,
                                       int local_playing);

#endif /* PLAYER_AUDIO_AUDIO_POLICY_H */
