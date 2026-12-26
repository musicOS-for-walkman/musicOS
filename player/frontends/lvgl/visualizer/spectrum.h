/* visualizer/spectrum.h - FFT and log-band mapping for the spectrum view.
 *
 * No LVGL dependency: the host test drives this directly with synthetic PCM.
 */
#ifndef PLAYER_VISUALIZER_SPECTRUM_H
#define PLAYER_VISUALIZER_SPECTRUM_H

#include <stdint.h>

#define VIS_FFT_SIZE 8192
/* Spectrum bars are a fixed pixel grid: 5 px bar + 2 px gap.  The band count
 * is derived from the plot width so the spacing stays uniform instead of
 * 404/60 = 6.73 px per slot (bars drifting between 4 and 5 px). */
#define VIS_FFT_PLOT_W 404
#define VIS_BAR_W 5
#define VIS_BAR_GAP 2
#define VIS_FFT_BANDS ((VIS_FFT_PLOT_W + VIS_BAR_GAP) / (VIS_BAR_W + VIS_BAR_GAP))
/* Centre the grid if the plot width is not an exact multiple. */
#define VIS_FFT_X0 ((VIS_FFT_PLOT_W - (VIS_FFT_BANDS * VIS_BAR_W + \
                    (VIS_FFT_BANDS - 1) * VIS_BAR_GAP)) / 2)
#define VIS_FMIN 30.0
#define VIS_FMAX 16000.0

typedef struct {
    float re[VIS_FFT_SIZE];
    float im[VIS_FFT_SIZE];
    float window[VIS_FFT_SIZE];
    float mag[VIS_FFT_SIZE / 2];
    float band_amp[VIS_FFT_BANDS];   /* smoothed linear amplitude */
    float band_peak_db[VIS_FFT_BANDS]; /* falloff limit, dBFS */
    int bin_lo[VIS_FFT_BANDS];
    int bin_hi[VIS_FFT_BANDS];
    double band_center[VIS_FFT_BANDS];
    int sample_rate;
    int ready;
    double peak_hz;
    double peak_db;
    double level_db;                 /* input RMS */
} VisSpectrum;

void vis_spectrum_init(VisSpectrum *s, int sample_rate);
void vis_spectrum_reset(VisSpectrum *s);
void vis_spectrum_set_rate(VisSpectrum *s, int sample_rate);
/* Consumes the newest window of interleaved PCM.  `frames` may be 0: the bars
 * then decay and the peak readout clears, which is what pause/stop uses. */
void vis_spectrum_process(VisSpectrum *s, const int16_t *pcm, int frames,
                          int channels);

double vis_spectrum_band_db(const VisSpectrum *s, int band);
double vis_spectrum_band_peak_db(const VisSpectrum *s, int band);
double vis_spectrum_peak_hz(const VisSpectrum *s);
double vis_spectrum_peak_db(const VisSpectrum *s);
double vis_spectrum_level_db(const VisSpectrum *s);

#endif /* PLAYER_VISUALIZER_SPECTRUM_H */
