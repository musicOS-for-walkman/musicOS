/* visualizer/levels.h - small helpers shared by the scope and tape views. */
#ifndef PLAYER_VISUALIZER_LEVELS_H
#define PLAYER_VISUALIZER_LEVELS_H

#include <math.h>
#include <stdint.h>

typedef struct {
    float rms[2];    /* linear RMS, 0..1 */
    float peak[2];   /* linear absolute peak, 0..1 */
} VisLevels;

static inline void vis_pcm_levels(const int16_t *pcm, int frames, int channels,
                                  VisLevels *out) {
    if (!out) return;
    out->rms[0] = out->rms[1] = 0.0f;
    out->peak[0] = out->peak[1] = 0.0f;
    if (!pcm || frames <= 0) return;
    if (channels < 1) channels = 1;
    double sum[2] = {0.0, 0.0};
    double peak[2] = {0.0, 0.0};
    for (int i = 0; i < frames; i++) {
        for (int ch = 0; ch < 2; ch++) {
            int src = channels == 1 ? 0 : ch;
            double v = (double)pcm[i * channels + src] / 32768.0;
            sum[ch] += v * v;
            double a = v < 0 ? -v : v;
            if (a > peak[ch]) peak[ch] = a;
        }
    }
    for (int ch = 0; ch < 2; ch++) {
        out->rms[ch] = (float)sqrt(sum[ch] / frames);
        out->peak[ch] = (float)peak[ch];
    }
}

static inline double vis_lin_to_db(double v) {
    if (v < 1e-7) v = 1e-7;
    return 20.0 * log10(v);
}

#endif /* PLAYER_VISUALIZER_LEVELS_H */
