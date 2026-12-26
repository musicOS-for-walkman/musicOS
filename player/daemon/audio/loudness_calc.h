/* audio/loudness_calc.h - EBU R128 / BS.1770 integrated loudness.
 *
 * The meter is fed 48 kHz float samples.  The player resamples the decoder
 * output to 48 kHz before calling it, so the K-weighting coefficients are the
 * standard 48 kHz ones.  This is an attenuation-only loudness normalizer, so
 * only integrated LUFS is needed; true peak is not.
 */
#ifndef PLAYER_AUDIO_LOUDNESS_CALC_H
#define PLAYER_AUDIO_LOUDNESS_CALC_H

#include <stddef.h>

typedef struct LoudnessMeter LoudnessMeter;

LoudnessMeter *loudness_meter_new(int sample_rate, int channels);
void loudness_meter_free(LoudnessMeter *m);
/* interleaved float in [-1,1]; returns 0 on success, -1 on input error. */
int loudness_meter_feed(LoudnessMeter *m, const float *samples, size_t frames);
/* Integrated LUFS.  Returns 0 and writes *lufs on success; -1 when there are
 * no gated blocks (silence or too short). */
int loudness_meter_finish(LoudnessMeter *m, double *lufs);

#endif /* PLAYER_AUDIO_LOUDNESS_CALC_H */
