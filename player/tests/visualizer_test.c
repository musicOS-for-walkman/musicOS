/* visualizer_test.c - host checks for the FFT/band mapping (no LVGL).
 *
 *   make visualizer-test && ./visualizer_test
 */
#include "frontends/lvgl/visualizer/spectrum.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI 3.14159265358979323846

static int failures;

static void check(int ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static void fill_tone(int16_t *pcm, int frames, double hz, double amp) {
    for (int i = 0; i < frames; i++) {
        int16_t v = (int16_t)(sin(2.0 * PI * hz * i / 44100.0) * amp * 32000.0);
        pcm[i * 2] = v;
        pcm[i * 2 + 1] = v;
    }
}

int main(void) {
    VisSpectrum s;
    vis_spectrum_init(&s, 44100);

    check(s.bin_lo[0] >= 1, "first band skips DC");
    check(s.bin_hi[VIS_FFT_BANDS - 1] <= VIS_FFT_SIZE / 2,
          "last band stays inside Nyquist");
    int monotonic = 1;
    for (int i = 0; i < VIS_FFT_BANDS; i++) {
        if (s.bin_lo[i] > s.bin_hi[i]) monotonic = 0;
        if (i > 0 && s.bin_lo[i] < s.bin_lo[i - 1]) monotonic = 0;
    }
    check(monotonic, "band bin edges are monotonic");

    int16_t pcm[VIS_FFT_SIZE * 2];
    fill_tone(pcm, VIS_FFT_SIZE, 1000.0, 0.5);
    for (int i = 0; i < 8; i++)
        vis_spectrum_process(&s, pcm, VIS_FFT_SIZE, 2);

    double peak = vis_spectrum_peak_hz(&s);
    printf("     peak %.1f Hz, level %.1f dB\n", peak,
           vis_spectrum_level_db(&s));
    check(peak > 950.0 && peak < 1050.0, "1 kHz tone peaks near 1 kHz");

    int best = 0;
    for (int i = 1; i < VIS_FFT_BANDS; i++)
        if (vis_spectrum_band_db(&s, i) > vis_spectrum_band_db(&s, best))
            best = i;
    printf("     loudest band %d at %.1f dB, peak-hold %.1f dB\n", best,
           vis_spectrum_band_db(&s, best),
           vis_spectrum_band_peak_db(&s, best));
    check(vis_spectrum_band_db(&s, best) > -12.0,
          "1 kHz tone fills its band above -12 dB");

    vis_spectrum_reset(&s);
    check(vis_spectrum_band_db(&s, best) <= -59.0,
          "reset clears every band");
    check(vis_spectrum_peak_hz(&s) < 1.0, "reset clears the peak readout");

    memset(pcm, 0, sizeof(pcm));
    for (int i = 0; i < 8; i++)
        vis_spectrum_process(&s, pcm, VIS_FFT_SIZE, 2);
    int quiet = 1;
    for (int i = 0; i < VIS_FFT_BANDS; i++)
        if (vis_spectrum_band_db(&s, i) > -59.0) quiet = 0;
    check(quiet, "silence decays to the floor");

    if (failures) {
        printf("RESULT=FAIL (%d)\n", failures);
        return 1;
    }
    printf("RESULT=PASS\n");
    return 0;
}
