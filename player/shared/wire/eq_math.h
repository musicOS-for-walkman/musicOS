/* wire/eq_math.h - pure display & biquad math model for the EQ page.
 *
 * C port of the model in ../eq-prototype/index.html: five biquad bands, the
 * three macro knobs, built-in presets, preamp, Q37 stability checks, and the
 * 241-point response curve.  This layer stays pure (no ALSA, /proc, or disk
 * I/O); hardware table packing and persistence live in eq_table/eq_backend/
 * eq_profile.
 *
 * All frequencies are Hz, gains are dB.  Coefficients are normalized so
 * a0 == 1, matching the tone-table contract (b0, b1, b2, -a1, -a2).
 */
#ifndef PLAYER_EQ_MODEL_H
#define PLAYER_EQ_MODEL_H

#include <stddef.h>

#define EQ_BANDS   5
#define EQ_GRID_N  241
#define EQ_Q37_SCALE 137438953472.0  /* 2^37 */

typedef enum {
    EQ_TYPE_LS = 0,   /* low shelf  */
    EQ_TYPE_PK,       /* peaking    */
    EQ_TYPE_HS,       /* high shelf */
    EQ_TYPE_NOTCH,    /* notch      */
    EQ_TYPE_AP,       /* all-pass   */
    EQ_TYPE_COUNT
} EqType;

typedef enum {
    EQ_FAMILY_44K1 = 0,  /* tone clock 176.4 kHz */
    EQ_FAMILY_48K        /* tone clock 192 kHz   */
} EqFamily;

typedef enum {
    EQ_VIEW_SIMPLE = 0,
    EQ_VIEW_PRO
} EqView;

typedef enum {
    EQ_PRESET_FLAT = 0,
    EQ_PRESET_BASS,
    EQ_PRESET_VOCAL,
    EQ_PRESET_TREBLE,
    EQ_PRESET_COUNT
} EqPreset;

typedef struct {
    EqType type;
    double fc;
    double q;
    double gain;
    int on;
} EqBand;

typedef struct {
    EqView view;
    EqFamily family;
    EqBand band[EQ_BANDS];
    int preamp_auto;
    double preamp_manual;
    int dirty;
} EqState;

typedef struct {
    double b0, b1, b2, a1, a2;
} EqCoef;

/* One evaluation of the current state at the tone clock.  The UI redraws from
 * this snapshot instead of recomputing per widget. */
typedef struct {
    double fs;
    double grid[EQ_GRID_N];
    EqCoef coef[EQ_BANDS];
    double section_db[EQ_BANDS][EQ_GRID_N];
    double combined[EQ_GRID_N];
    int enabled[EQ_BANDS];
    int enabled_count;
    double preamp;
    double peak;
    double raw_peak;
} EqChain;

void eq_state_init(EqState *st);
/* Deterministic sample used by --dump/screenshots (same values as the
 * prototype's ?demo=1). */
void eq_state_demo(EqState *st);

EqCoef eq_biquad(const EqBand *band, double fs);
double eq_response_db(const EqCoef *c, double f, double fs);
int    eq_is_stable(const EqCoef *c);
int    eq_is_encodable(const EqCoef *c);

long long eq_q37(double v);
void      eq_hex40(long long v, char out[11]);

void eq_compute_chain(const EqState *st, EqChain *out);

double eq_family_fs(EqFamily f);
const char *eq_family_label(EqFamily f);
const char *eq_clock_label(EqFamily f);
const char *eq_type_name(EqType t);

void eq_fmt_hz(double f, char *buf, size_t n);
void eq_fmt_db(double db, char *buf, size_t n);

/* Macro knobs: 0 = bass, 1 = mid, 2 = treble.  Setting a knob rewrites the
 * bands the prototype maps it to (bass also drives band 2 at 0.5x, treble
 * band 4 at 0.5x). */
double eq_knob_value(const EqState *st, int knob);
void   eq_set_knob(EqState *st, int knob, double value);

int         eq_active_preset(const EqState *st);  /* -1 = custom */
const char *eq_preset_name(int preset);
void        eq_apply_preset(EqState *st, int preset);
void        eq_reset_flat(EqState *st);

/* Returns NULL when the state can be applied, otherwise a human-readable
 * reason in `buf`.  UI-only builds use it to demonstrate the refusal path. */
const char *eq_validate(const EqState *st, const EqChain *chain,
                        char *buf, size_t n);

#endif /* PLAYER_EQ_MODEL_H */
