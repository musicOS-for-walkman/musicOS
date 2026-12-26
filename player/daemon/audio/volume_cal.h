/* audio/volume_cal.h - measured DAC volume-step curve.
 *
 * The CXD3778GF master-volume table gives no public dB-per-step mapping (the
 * registers hold vendor gain codes; see docs/decisions/0082).  The in-device
 * calibration tool matches loudness by ear while using the exact PCM trim as
 * a ruler, then stores the resulting relative level curve here.
 *
 * db[step] is the output level relative to db[ref_step] in dB: higher master
 * volume steps are louder, so db[] increases with step.  The loudness
 * normalizer later solves db[user] - db[trimmed] = attenuation.
 */
#ifndef PLAYER_AUDIO_VOLUME_CAL_H
#define PLAYER_AUDIO_VOLUME_CAL_H

#define VOLUME_CAL_POINTS       121
#define VOLUME_CAL_ANCHOR_STEP  20
#define VOLUME_CAL_ANCHOR_BASE  40
#define VOLUME_CAL_ANCHOR_COUNT 4

typedef enum {
    VOLUME_CAL_ROUTE_SE_LG = 0,  /* 3.5mm single-ended, normal gain (TYPE_Z) */
    VOLUME_CAL_ROUTE_SE_HG = 1,  /* 3.5mm single-ended, high gain (TYPE_A fixed) */
    VOLUME_CAL_ROUTE_BTL_50 = 2, /* 4.4mm balanced, normal gain */
    VOLUME_CAL_ROUTE_BTL_100 = 3,/* 4.4mm balanced, high gain */
    VOLUME_CAL_ROUTE_COUNT
} VolumeCalRoute;

typedef struct {
    int valid;
    int ref_step;
    double db[VOLUME_CAL_POINTS];
} VolumeCalCurve;

const char *volume_cal_route_name(VolumeCalRoute route);
const char *volume_cal_route_key(VolumeCalRoute route);

/* Build a 121-point curve from `count` measured segment deltas (each segment
 * is `seg_step` master-volume steps starting at `base_step`).  The region
 * below base_step is extrapolated with the first delta, above the last
 * measured segment with the last delta.  Returns 0 on success. */
int volume_cal_build(const double *deltas, int count, int base_step,
                     int seg_step, VolumeCalCurve *out);

int volume_cal_curve_valid(const VolumeCalCurve *curve);

int volume_cal_load(VolumeCalRoute route, VolumeCalCurve *out);
int volume_cal_save(VolumeCalRoute route, const VolumeCalCurve *curve);
/* Number of routes with a saved curve (0..VOLUME_CAL_ROUTE_COUNT). */
int volume_cal_saved_count(void);

/* UI volume 0..120 is the DAC master-volume raw step; these are identity
 * converters (range-clamped) kept for call sites that name the two axes. */
int volume_cal_ui_to_raw(int ui_volume);
int volume_cal_raw_to_ui(int raw_step);

/* The ALSA `Master` control is a 0..100 percentage while the UI/DAC axis is
 * the 0..120 raw step (ADR-0083), so it needs its own conversion.  It is
 * rounded to nearest and maps 120 raw -> 100%, which keeps the pre-0083 level
 * for a migrated volume (raw 42 -> 35%). */
int volume_cal_master_pct(int raw_step);

/* Convert an attenuation (gain_db <= 0) at `raw_step` (0..120) into the
 * number of master-volume steps to remove.  Returns 0 and fills *out_steps on
 * success; -1 when no curve is available or gain_db > 0 (only attenuates). */
int volume_cal_trim_steps(VolumeCalRoute route, int raw_step, double gain_db,
                          int *out_steps);
/* Same, taking the UI volume 0..120 (== raw step). */
int volume_cal_trim_steps_ui(VolumeCalRoute route, int ui_volume, double gain_db,
                             int *out_steps);

#endif /* PLAYER_AUDIO_VOLUME_CAL_H */
