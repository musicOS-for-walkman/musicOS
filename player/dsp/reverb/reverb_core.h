// SPDX-License-Identifier: MIT
/* reverb_core.h - pure C99 Freeverb-style stereo reverb (RFC-0004).
 *
 * Zero heap allocation per block, zero external dependencies, supports
 * 44.1 / 48 / 88.2 / 96 / 176.4 / 192 kHz stereo PCM.
 */
#ifndef MUSICOS_DSP_REVERB_CORE_H
#define MUSICOS_DSP_REVERB_CORE_H

#include <stddef.h>
#include <stdint.h>

#define REVERB_NUM_COMBS       8
#define REVERB_NUM_ALLPASSES   4
#define REVERB_MAX_RATE        192000u
#define REVERB_MAX_PREDELAY_MS 80
/* Ceiling delay buffer sizes at 192 kHz (scale ~4.354x over 44.1 kHz). */
#define REVERB_MAX_COMB_LEN    7200
#define REVERB_MAX_AP_LEN      2600
#define REVERB_MAX_PREDELAY    ((REVERB_MAX_RATE / 1000u) * (uint32_t)REVERB_MAX_PREDELAY_MS + 16u)

typedef enum {
    REVERB_PRESET_ROOM = 0,
    REVERB_PRESET_HALL = 1,
    REVERB_PRESET_STUDIO = 2,
    REVERB_PRESET_CUSTOM = 3
} ReverbPreset;

typedef struct {
    ReverbPreset preset;
    float room_size;   /* 0.0 .. 1.0 */
    float damping;     /* 0.0 .. 1.0 */
    int wet_pct;       /* 0 .. 100 */
    int pre_delay_ms;  /* 0 .. 80 */
    int freeze;        /* 0 or 1 */
} ReverbParams;

typedef struct {
    float buf[REVERB_MAX_COMB_LEN];
    int len;
    int idx;
    float filter_store;
} ReverbComb;

typedef struct {
    float buf[REVERB_MAX_AP_LEN];
    int len;
    int idx;
} ReverbAllpass;

typedef struct {
    uint32_t sample_rate;
    ReverbParams params;
    /* Derived smoothed/effective coefficients. */
    float feedback;
    float damp1;
    float damp2;
    float wet_gain;
    float dry_gain;
    float input_gain;
    int pre_delay_frames;
    int pre_idx;
    ReverbComb comb_l[REVERB_NUM_COMBS];
    ReverbComb comb_r[REVERB_NUM_COMBS];
    ReverbAllpass ap_l[REVERB_NUM_ALLPASSES];
    ReverbAllpass ap_r[REVERB_NUM_ALLPASSES];
    float pre_l[REVERB_MAX_PREDELAY];
    float pre_r[REVERB_MAX_PREDELAY];
} ReverbState;

void reverb_params_default(ReverbParams *p);
void reverb_params_apply_preset(ReverbParams *p, ReverbPreset preset);
const char *reverb_preset_name(ReverbPreset preset);
int reverb_preset_parse(const char *name, ReverbPreset *out);

void reverb_init(ReverbState *st, uint32_t sample_rate, const ReverbParams *p);
void reverb_reset(ReverbState *st);
void reverb_set_params(ReverbState *st, const ReverbParams *p);

/* Process stereo interleaved float frames in [-1.0, +1.0].
 * Returns 1 if any output sample clipped above +-1.0, 0 otherwise. */
int reverb_process_f32(ReverbState *st, const float *in, float *out, size_t frames);

/* Process stereo interleaved full-scale int32_t frames.
 * Returns 1 if any output sample saturated, 0 otherwise. */
int reverb_process_s32(ReverbState *st, const int32_t *in, int32_t *out, size_t frames);

#endif /* MUSICOS_DSP_REVERB_CORE_H */
