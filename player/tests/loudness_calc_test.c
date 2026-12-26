/* loudness_calc_test.c - BS.1770 sanity check with synthetic 1 kHz tones. */
#include "daemon/audio/loudness_calc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

static double measure(double peak_dbfs, int channels, double seconds) {
    const int rate = 48000;
    LoudnessMeter *m = loudness_meter_new(rate, channels);
    CHECK(m != NULL);
    if (!m) return -999.0;
    size_t frames = (size_t)(seconds * rate);
    float *buf = calloc((size_t)channels * 4096, sizeof(float));
    CHECK(buf != NULL);
    if (!buf) { loudness_meter_free(m); return -999.0; }
    double amp = pow(10.0, peak_dbfs / 20.0);
    size_t done = 0;
    while (done < frames) {
        size_t n = frames - done > 4096 ? 4096 : frames - done;
        for (size_t i = 0; i < n; i++) {
            double t = (double)(done + i) / rate;
            float v = (float)(amp * sin(2.0 * M_PI * 1000.0 * t));
            for (int c = 0; c < channels; c++) buf[i * (size_t)channels + c] = v;
        }
        CHECK(loudness_meter_feed(m, buf, n) == 0);
        done += n;
    }
    double lufs = -999.0;
    int rc = loudness_meter_finish(m, &lufs);
    CHECK(rc == 0);
    free(buf);
    loudness_meter_free(m);
    return rc == 0 ? lufs : -999.0;
}

int main(void) {
    /* BS.1770 reference: a 1 kHz sine at -20 dBFS peak in *both* channels
     * reads -20.0 LUFS.  The +0.7 dB K-weighting at 1 kHz, the +3.01 dB
     * stereo sum and the -0.691 offset cancel on this test signal. */
    double l20 = measure(-20.0, 2, 5.0);
    printf("stereo -20 dBFS peak: %.2f LUFS (expect ~-20.00)\n", l20);
    CHECK(fabs(l20 - (-20.0)) < 0.3);
    double l30 = measure(-30.0, 2, 5.0);
    printf("stereo -30 dBFS peak: %.2f LUFS (expect ~-30.00)\n", l30);
    CHECK(fabs(l30 - (-30.0)) < 0.3);
    double lm = measure(-20.0, 1, 5.0);
    printf("mono -20 dBFS peak: %.2f LUFS (expect ~-22.99)\n", lm);
    CHECK(fabs(lm - (-22.99)) < 0.3);

    LoudnessMeter *sil = loudness_meter_new(48000, 2);
    CHECK(sil != NULL);
    double l = -999.0;
    CHECK(loudness_meter_finish(sil, &l) == -1);
    loudness_meter_free(sil);

    if (failures) {
        fprintf(stderr, "loudness_calc_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("loudness_calc_test: PASS\n");
    return 0;
}
