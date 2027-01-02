/* visualizer/spectrum.h - FFT and log-band mapping for the spectrum view.
 *
 * No LVGL dependency: the host test drives this directly with synthetic PCM.
 */
#ifndef PLAYER_VISUALIZER_SPECTRUM_H
#define PLAYER_VISUALIZER_SPECTRUM_H

#include <stdint.h>

#define VIS_FFT_SIZE 8192
#define VIS_FFT_BANDS 36
#define VIS_FMIN 30.0
#define VIS_FMAX 16000.0

typedef struct {
    /* The transform takes two samples as one complex number, so it is half as
     * long as the window. */
    float re[VIS_FFT_SIZE / 2];
    float im[VIS_FFT_SIZE / 2];
    float window[VIS_FFT_SIZE];
    float cosine[VIS_FFT_SIZE / 2];
    float sine[VIS_FFT_SIZE / 2];
    float mag[VIS_FFT_SIZE / 2];
    float band_amp[VIS_FFT_BANDS];   /* smoothed linear amplitude */
    float band_peak_db[VIS_FFT_BANDS]; /* peak mark, dBFS */
    float band_wait[VIS_FFT_BANDS];    /* s until the mark starts to drop */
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
 * then decay and the peak readout clears, which is what pause/stop uses.
 *
 * `dt` is the time since the previous call, in seconds.  Bars and peak marks
 * move by time, so they look the same at 30 and 60 fps.  dt <= 0 (the first
 * frame) counts as one 30 fps frame. */
void vis_spectrum_process(VisSpectrum *s, const int16_t *pcm, int frames,
                          int channels, double dt);

double vis_spectrum_band_db(const VisSpectrum *s, int band);
double vis_spectrum_band_peak_db(const VisSpectrum *s, int band);
double vis_spectrum_peak_hz(const VisSpectrum *s);
double vis_spectrum_peak_db(const VisSpectrum *s);
double vis_spectrum_level_db(const VisSpectrum *s);
/* 1 while a bar or a mark is still above the floor. */
int vis_spectrum_moving(const VisSpectrum *s);

#endif /* PLAYER_VISUALIZER_SPECTRUM_H */
