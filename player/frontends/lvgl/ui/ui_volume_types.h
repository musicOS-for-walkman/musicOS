/* ui_volume_types.h - frontend-safe volume/fader constants and pure helpers.
 *
 * The frontend may not include core/volume_fader.h, audio/volume_cal.h or
 * volume_state.h (ADR-0100 A13).  These are the pure numeric definitions and
 * coordinate conversions the volume popup and settings pages share; the
 * daemon remains the owner of the real volume/calibration state.
 */
#ifndef PLAYER_UI_VOLUME_TYPES_H
#define PLAYER_UI_VOLUME_TYPES_H

#include <math.h>

#define VOLUME_FADER_MIN (-300)
#define VOLUME_FADER_MAX 0
#define VOLUME_FADER_UNITY_Q20 (1 << 20)
#define AUDIO_GAIN_UNITY_Q20 (1 << 20)

#define VOLUME_STEP_DEFAULT 5
#define VOLUME_STEP_MIN 1
#define VOLUME_STEP_MAX 10

#define VOLUME_CAL_POINTS       121
#define VOLUME_CAL_ANCHOR_STEP  20
#define VOLUME_CAL_ANCHOR_BASE  40
#define VOLUME_CAL_ANCHOR_COUNT 4

typedef enum {
    VOLUME_CAL_ROUTE_SE_LG = 0,
    VOLUME_CAL_ROUTE_SE_HG = 1,
    VOLUME_CAL_ROUTE_BTL_50 = 2,
    VOLUME_CAL_ROUTE_BTL_100 = 3,
    VOLUME_CAL_ROUTE_COUNT
} VolumeCalRoute;

typedef struct {
    int valid;
    int ref_step;
    double db[VOLUME_CAL_POINTS];
} VolumeCalCurve;

static inline int volume_fader_q20_to_pos(int q20) {
    if (q20 <= 1) return VOLUME_FADER_MIN;
    double db = 20.0 * log10((double)q20 / (double)VOLUME_FADER_UNITY_Q20);
    int pos = (int)lround(db * 10.0);
    if (pos < VOLUME_FADER_MIN + 1) pos = VOLUME_FADER_MIN + 1;
    if (pos > VOLUME_FADER_MAX) pos = VOLUME_FADER_MAX;
    return pos;
}

static inline int volume_fader_pos_to_q20(int pos) {
    if (pos <= VOLUME_FADER_MIN) return 1;
    double db = (double)pos / 10.0;
    int q = (int)lround(pow(10.0, db / 20.0) * (double)VOLUME_FADER_UNITY_Q20);
    if (q < 1) q = 1;
    if (q > VOLUME_FADER_UNITY_Q20) q = VOLUME_FADER_UNITY_Q20;
    return q;
}

#endif /* PLAYER_UI_VOLUME_TYPES_H */
