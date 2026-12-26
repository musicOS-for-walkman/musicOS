/* page_volume_fader.h - pure source-fader coordinate mapping (ADR-0091 D4).
 *
 * Coordinate: deci-dB in [VOLUME_FADER_MIN, VOLUME_FADER_MAX] = [-300, 0].
 * -300 is the mute endpoint (-inf), 0 is unity (0.0 dB); interior points are
 * exact deci-dB values, so the slider and the Q20 gain round-trip.
 * (2026-11-19 review P1-3: the first version mapped every legal position to
 * mute.)  Header-only so the mapping is unit-testable without LVGL.
 */
#ifndef PLAYER_CORE_VOLUME_FADER_H
#define PLAYER_CORE_VOLUME_FADER_H

#include <math.h>

#define VOLUME_FADER_MIN (-300)
#define VOLUME_FADER_MAX 0
#define VOLUME_FADER_UNITY_Q20 (1 << 20)

static inline int volume_fader_q20_to_pos(int q20) {
    if (q20 <= 1) return VOLUME_FADER_MIN;          /* mute endpoint */
    double db = 20.0 * log10((double)q20 / (double)VOLUME_FADER_UNITY_Q20);
    int pos = (int)lround(db * 10.0);
    if (pos < VOLUME_FADER_MIN + 1) pos = VOLUME_FADER_MIN + 1;
    if (pos > VOLUME_FADER_MAX) pos = VOLUME_FADER_MAX;
    return pos;
}

static inline int volume_fader_pos_to_q20(int pos) {
    if (pos <= VOLUME_FADER_MIN) return 1;          /* mute endpoint */
    double db = (double)pos / 10.0;
    int q = (int)lround(pow(10.0, db / 20.0) * (double)VOLUME_FADER_UNITY_Q20);
    if (q < 1) q = 1;
    if (q > VOLUME_FADER_UNITY_Q20) q = VOLUME_FADER_UNITY_Q20;
    return q;
}

/* AVRCP absolute volume (0..127, as BlueALSA reports it) <-> source fader Q20.
 *
 * A phone slider is a linear amplitude control, so the mix-mode mapping keeps
 * it linear in amplitude: 127 = unity, 64 = -6 dB, 0 = the mute endpoint.  It
 * is NOT the master volume curve - mapping the phone onto the shared DAC table
 * is exactly what ADR-0092 D2.1 forbids while a mix session is open. */
static inline int volume_fader_avrcp_to_q20(int level) {
    if (level <= 0) return 1;                       /* mute endpoint */
    if (level > 127) level = 127;
    int q = (int)lround((double)level * (double)VOLUME_FADER_UNITY_Q20 / 127.0);
    if (q < 1) q = 1;
    if (q > VOLUME_FADER_UNITY_Q20) q = VOLUME_FADER_UNITY_Q20;
    return q;
}

static inline int volume_fader_q20_to_avrcp(int q20) {
    if (q20 <= 1) return 0;
    if (q20 >= VOLUME_FADER_UNITY_Q20) return 127;
    int level = (int)lround((double)q20 * 127.0 / (double)VOLUME_FADER_UNITY_Q20);
    if (level < 0) level = 0;
    if (level > 127) level = 127;
    return level;
}

#endif /* PLAYER_CORE_VOLUME_FADER_H */
