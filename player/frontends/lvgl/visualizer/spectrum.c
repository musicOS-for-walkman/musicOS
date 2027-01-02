/* visualizer/spectrum.c - see spectrum.h.
 *
 * A radix-2 transform of the 8192 newest samples.  Real input is packed into
 * half as many complex numbers and taken apart afterwards, and the sines come
 * from a table: about a third of the work of the direct way.
 */
#include "frontends/lvgl/visualizer/spectrum.h"
#include "frontends/lvgl/ui/ui_motion.h"

#include <math.h>
#include <string.h>

#define VIS_PI 3.14159265358979323846

#define FIRST_FRAME_S 0.033

static double amp_to_db(double amp) {
    if (amp < 1e-7) amp = 1e-7;
    double db = 20.0 * log10(amp);
    if (db < -60.0) db = -60.0;
    if (db > 0.0) db = 0.0;
    return db;
}

static void build_bins(VisSpectrum *s) {
    int rate = s->sample_rate > 0 ? s->sample_rate : 44100;
    double ratio = VIS_FMAX / VIS_FMIN;
    for (int i = 0; i < VIS_FFT_BANDS; i++) {
        double lo = VIS_FMIN * pow(ratio, (double)i / VIS_FFT_BANDS);
        double hi = VIS_FMIN * pow(ratio, (double)(i + 1) / VIS_FFT_BANDS);
        int b0 = (int)(lo * VIS_FFT_SIZE / rate);
        int b1 = (int)(hi * VIS_FFT_SIZE / rate);
        if (b0 < 1) b0 = 1;
        if (b1 <= b0) b1 = b0 + 1;
        if (b0 > VIS_FFT_SIZE / 2 - 1) b0 = VIS_FFT_SIZE / 2 - 1;
        if (b1 > VIS_FFT_SIZE / 2) b1 = VIS_FFT_SIZE / 2;
        if (b1 <= b0) b1 = b0 + 1;
        s->bin_lo[i] = b0;
        s->bin_hi[i] = b1;
        s->band_center[i] = sqrt(lo * hi);
    }
    s->ready = 1;
}

void vis_spectrum_init(VisSpectrum *s, int sample_rate) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    for (int i = 0; i < VIS_FFT_SIZE; i++)
        s->window[i] = (float)(0.5 - 0.5 * cos(2.0 * VIS_PI * i /
                                              (VIS_FFT_SIZE - 1)));
    for (int i = 0; i < VIS_FFT_SIZE / 2; i++) {
        s->cosine[i] = (float)cos(2.0 * VIS_PI * i / VIS_FFT_SIZE);
        s->sine[i] = (float)-sin(2.0 * VIS_PI * i / VIS_FFT_SIZE);
    }
    s->sample_rate = sample_rate > 0 ? sample_rate : 44100;
    build_bins(s);
    vis_spectrum_reset(s);
}

void vis_spectrum_reset(VisSpectrum *s) {
    if (!s) return;
    for (int i = 0; i < VIS_FFT_BANDS; i++) {
        s->band_amp[i] = 0.0f;
        s->band_peak_db[i] = -60.0f;
        s->band_wait[i] = 0.0f;
    }
    s->peak_hz = 0.0;
    s->peak_db = -60.0;
    s->level_db = -60.0;
}

void vis_spectrum_set_rate(VisSpectrum *s, int sample_rate) {
    if (!s || sample_rate <= 0 || sample_rate == s->sample_rate) return;
    s->sample_rate = sample_rate;
    build_bins(s);
}

static void fft(VisSpectrum *s) {
    enum { N = VIS_FFT_SIZE / 2 };
    float *re = s->re, *im = s->im;
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float tr = re[i]; re[i] = re[j]; re[j] = tr;
            float ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    for (int half = 1; half < N; half <<= 1) {
        const int step = N / half;      /* in a table for 2 N */
        for (int k = 0; k < half; k++) {
            const float c = s->cosine[k * step], w = s->sine[k * step];
            for (int a = k; a < N; a += 2 * half) {
                const int b = a + half;
                float vr = re[b] * c - im[b] * w;
                float vi = re[b] * w + im[b] * c;
                re[b] = re[a] - vr;
                im[b] = im[a] - vi;
                re[a] += vr;
                im[a] += vi;
            }
        }
    }
    /* Even and odd samples were the two parts of each number. */
    s->mag[0] = 0.0f;
    for (int k = 1; k < N; k++) {
        const int m = N - k;
        float er = 0.5f * (re[k] + re[m]), ei = 0.5f * (im[k] - im[m]);
        float or_ = 0.5f * (im[k] + im[m]), oi = 0.5f * (re[m] - re[k]);
        float xr = er + or_ * s->cosine[k] - oi * s->sine[k];
        float xi = ei + or_ * s->sine[k] + oi * s->cosine[k];
        s->mag[k] = sqrtf(xr * xr + xi * xi);
    }
}

/* A louder bar lifts its mark.  The mark then waits, and drops. */
static void move_mark(VisSpectrum *s, int i, double db, double dt) {
    if (db >= s->band_peak_db[i]) {
        s->band_peak_db[i] = (float)db;
        s->band_wait[i] = (float)UI_M_HOLD_S;
        return;
    }
    s->band_wait[i] -= (float)dt;
    if (s->band_wait[i] > 0) return;
    double late = -s->band_wait[i] < dt ? -s->band_wait[i] : dt;
    s->band_peak_db[i] -= (float)(late * UI_M_DROP_DB);
    if (s->band_peak_db[i] < db) s->band_peak_db[i] = (float)db;
}

void vis_spectrum_process(VisSpectrum *s, const int16_t *pcm, int frames,
                          int channels, double dt) {
    if (!s) return;
    if (dt <= 0.0) dt = FIRST_FRAME_S;
    const float rise = (float)(1.0 - exp(-dt / UI_M_RISE_S));
    const float fall = (float)(1.0 - exp(-dt / UI_M_FALL_S));
    if (!s->ready) build_bins(s);
    if (channels < 1) channels = 1;

    memset(s->re, 0, sizeof(s->re));
    memset(s->im, 0, sizeof(s->im));

    int n = frames;
    if (n > VIS_FFT_SIZE) n = VIS_FFT_SIZE;
    if (n < 0) n = 0;
    int start = frames > VIS_FFT_SIZE ? frames - VIS_FFT_SIZE : 0;
    int off = VIS_FFT_SIZE - n;
    double sum_sq = 0.0;

    for (int i = 0; i < n; i++) {
        double mono = 0.0;
        for (int c = 0; c < channels; c++)
            mono += pcm[(start + i) * channels + c];
        mono /= channels * 32768.0;
        sum_sq += mono * mono;
        const int at = off + i;
        ((at & 1) ? s->im : s->re)[at >> 1] = (float)mono * s->window[at];
    }

    double rms = n > 0 ? sqrt(sum_sq / n) : 0.0;
    s->level_db = amp_to_db(rms);

    if (n >= 8) {
        fft(s);
        double norm = 4.0 / VIS_FFT_SIZE; /* single-sided, Hann gain */

        double peak_amp = 0.0;
        int peak_bin = 0;
        for (int i = 0; i < VIS_FFT_BANDS; i++) {
            double best = 0.0;
            int span = s->bin_hi[i] - s->bin_lo[i];
            if (span >= 2) {
                for (int b = s->bin_lo[i]; b < s->bin_hi[i]; b++)
                    if (s->mag[b] > best) best = s->mag[b];
            } else {
                /* At the low end several log bands fall inside one FFT bin.
                 * Sampling the bin centre with linear interpolation keeps
                 * neighbouring bars from becoming identical blocks. */
                double pos = s->band_center[i] * VIS_FFT_SIZE / s->sample_rate;
                int b = (int)pos;
                double frac = pos - b;
                if (b < 1) { b = 1; frac = 0.0; }
                if (b >= VIS_FFT_SIZE / 2 - 1) {
                    b = VIS_FFT_SIZE / 2 - 2;
                    frac = 1.0;
                }
                best = s->mag[b] + (s->mag[b + 1] - s->mag[b]) * frac;
            }
            double amp = best * norm;
            s->band_amp[i] += ((float)amp - s->band_amp[i]) *
                              (amp > s->band_amp[i] ? rise : fall);
            move_mark(s, i, amp_to_db(s->band_amp[i]), dt);
        }
        for (int b = 1; b < VIS_FFT_SIZE / 2; b++) {
            if (s->mag[b] > peak_amp) { peak_amp = s->mag[b]; peak_bin = b; }
        }
        if (peak_amp > 0.0 && peak_bin > 0) {
            s->peak_hz = (double)peak_bin * s->sample_rate / VIS_FFT_SIZE;
            s->peak_db = amp_to_db(peak_amp * norm);
        } else {
            s->peak_hz = 0.0;
            s->peak_db = -60.0;
        }
    } else {
        for (int i = 0; i < VIS_FFT_BANDS; i++) {
            s->band_amp[i] -= s->band_amp[i] * fall;
            move_mark(s, i, amp_to_db(s->band_amp[i]), dt);
        }
        s->peak_hz = 0.0;
        s->peak_db = -60.0;
    }
}

double vis_spectrum_band_db(const VisSpectrum *s, int band) {
    if (!s || band < 0 || band >= VIS_FFT_BANDS) return -60.0;
    return amp_to_db(s->band_amp[band]);
}

double vis_spectrum_band_peak_db(const VisSpectrum *s, int band) {
    if (!s || band < 0 || band >= VIS_FFT_BANDS) return -60.0;
    return s->band_peak_db[band];
}

double vis_spectrum_peak_hz(const VisSpectrum *s) {
    return s ? s->peak_hz : 0.0;
}

double vis_spectrum_peak_db(const VisSpectrum *s) {
    return s ? s->peak_db : -60.0;
}

double vis_spectrum_level_db(const VisSpectrum *s) {
    return s ? s->level_db : -60.0;
}

int vis_spectrum_moving(const VisSpectrum *s) {
    for (int i = 0; s && i < VIS_FFT_BANDS; i++)
        if (s->band_peak_db[i] > -59.9f || amp_to_db(s->band_amp[i]) > -59.9)
            return 1;
    return 0;
}
