/* loudness_calc.c - see loudness_calc.h.
 *
 * BS.1770-4 K-weighting: a high-shelf pre-filter and an RLB high-pass, then
 * 400 ms blocks with 75% overlap.  Absolute gate -70 LUFS, relative gate
 * -10 LU.  Channel weights are 1.0 for L/R (and mono).  The -0.691 offset is
 * the standard calibration constant.
 */
#include "daemon/audio/loudness_calc.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK_FRAMES 19200   /* 400 ms at 48 kHz */
#define HOP_FRAMES    4800   /* 100 ms at 48 kHz */
#define ABS_GATE_LUFS (-70.0)
#define REL_GATE_LU    10.0
#define LOUDNESS_OFFSET (-0.691)

typedef struct {
    double b0, b1, b2, a1, a2;
} Biquad;

typedef struct {
    double x1, x2, y1, y2;
} BiquadState;

typedef struct {
    Biquad pre;
    Biquad rlb;
    BiquadState pre_s;
    BiquadState rlb_s;
} ChannelFilter;

struct LoudnessMeter {
    int rate;
    int channels;
    ChannelFilter *filters;
    double *history;       /* channels * BLOCK_FRAMES ring */
    int hist_pos;
    long long total_frames;
    long long since_block;
    double *block_energy;
    size_t blocks;
    size_t cap;
};

static Biquad biquad(double b0, double b1, double b2, double a1, double a2) {
    Biquad q = { b0, b1, b2, a1, a2 };
    return q;
}

static double biquad_run(const Biquad *q, BiquadState *s, double x) {
    double y = q->b0 * x + q->b1 * s->x1 + q->b2 * s->x2
             - q->a1 * s->y1 - q->a2 * s->y2;
    s->x2 = s->x1;
    s->x1 = x;
    s->y2 = s->y1;
    s->y1 = y;
    return y;
}

LoudnessMeter *loudness_meter_new(int sample_rate, int channels) {
    if (sample_rate != 48000 || channels < 1 || channels > 2) return NULL;
    LoudnessMeter *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->rate = sample_rate;
    m->channels = channels;
    m->filters = calloc((size_t)channels, sizeof(*m->filters));
    m->history = calloc((size_t)channels * BLOCK_FRAMES, sizeof(*m->history));
    if (!m->filters || !m->history) {
        free(m->filters);
        free(m->history);
        free(m);
        return NULL;
    }
    for (int c = 0; c < channels; c++) {
        /* BS.1770 48 kHz coefficients. */
        m->filters[c].pre = biquad(1.53512485958697, -2.69169618940638,
                                   1.19839281085285, -1.69065929318241,
                                   0.73248077421585);
        m->filters[c].rlb = biquad(1.0, -2.0, 1.0, -1.99004745483398,
                                   0.99007225036621);
    }
    return m;
}

void loudness_meter_free(LoudnessMeter *m) {
    if (!m) return;
    free(m->filters);
    free(m->history);
    free(m->block_energy);
    free(m);
}

static int push_block(LoudnessMeter *m) {
    double energy = 0.0;
    for (int c = 0; c < m->channels; c++) {
        const double *h = m->history + (size_t)c * BLOCK_FRAMES;
        double sum = 0.0;
        for (int i = 0; i < BLOCK_FRAMES; i++) sum += h[i] * h[i];
        energy += sum / (double)BLOCK_FRAMES;
    }
    if (m->blocks == m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 256;
        double *p = realloc(m->block_energy, cap * sizeof(*p));
        if (!p) return -1;
        m->block_energy = p;
        m->cap = cap;
    }
    m->block_energy[m->blocks++] = energy;
    return 0;
}

int loudness_meter_feed(LoudnessMeter *m, const float *samples, size_t frames) {
    if (!m || (!samples && frames)) return -1;
    for (size_t i = 0; i < frames; i++) {
        for (int c = 0; c < m->channels; c++) {
            double x = (double)samples[i * (size_t)m->channels + c];
            ChannelFilter *f = &m->filters[c];
            double y = biquad_run(&f->pre, &f->pre_s, x);
            y = biquad_run(&f->rlb, &f->rlb_s, y);
            m->history[(size_t)c * BLOCK_FRAMES + m->hist_pos] = y;
        }
        m->hist_pos = (m->hist_pos + 1) % BLOCK_FRAMES;
        m->total_frames++;
        m->since_block++;
        if (m->total_frames >= BLOCK_FRAMES && m->since_block >= HOP_FRAMES) {
            if (push_block(m) != 0) return -1;
            m->since_block = 0;
        }
    }
    return 0;
}

int loudness_meter_finish(LoudnessMeter *m, double *lufs) {
    if (!m || !lufs || m->blocks == 0) return -1;
    const double abs_energy = pow(10.0, (ABS_GATE_LUFS - LOUDNESS_OFFSET) / 10.0);
    double sum_abs = 0.0;
    size_t n_abs = 0;
    for (size_t i = 0; i < m->blocks; i++) {
        if (m->block_energy[i] > abs_energy) {
            sum_abs += m->block_energy[i];
            n_abs++;
        }
    }
    if (!n_abs) return -1;
    double rel = (sum_abs / (double)n_abs) * pow(10.0, -REL_GATE_LU / 10.0);
    double sum_rel = 0.0;
    size_t n_rel = 0;
    for (size_t i = 0; i < m->blocks; i++) {
        double e = m->block_energy[i];
        if (e > abs_energy && e > rel) {
            sum_rel += e;
            n_rel++;
        }
    }
    if (!n_rel) return -1;
    *lufs = LOUDNESS_OFFSET + 10.0 * log10(sum_rel / (double)n_rel);
    return 0;
}
