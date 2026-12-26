/* eq_table.c - see eq_table.h. */
#include "daemon/eq/eq_table.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const EqCoef kIdentity = {1.0, 0.0, 0.0, 0.0, 0.0};

static int coefs_encodable(const EqCoef c[EQ_BANDS]) {
    for (int i = 0; i < EQ_BANDS; i++)
        if (!eq_is_encodable(&c[i])) return 0;
    return 1;
}

static void set_error(char *err, size_t errn, const char *text) {
    if (err && errn) snprintf(err, errn, "%s", text);
}

void eq_table_word_write(uint8_t out[5], long long v) {
    if (!out) return;
    unsigned long long u = (unsigned long long)v & 0xFFFFFFFFFFULL;
    for (int i = 0; i < 5; i++)
        out[4 - i] = (uint8_t)((u >> (8 * i)) & 0xFF);
}

long long eq_table_word_read(const uint8_t in[5]) {
    if (!in) return 0;
    unsigned long long u = 0;
    for (int i = 0; i < 5; i++) u = (u << 8) | in[i];
    if (u & (1ULL << 39)) u |= ~0xFFFFFFFFFFULL;
    return (long long)u;
}

uint32_t eq_table_sum(const uint8_t body[EQ_TABLE_BODY]) {
    uint32_t sum = 0;
    if (!body) return 0;
    for (int i = 0; i < EQ_TABLE_BODY; i++) sum += body[i];
    return sum;
}

uint32_t eq_table_xor(const uint8_t body[EQ_TABLE_BODY]) {
    uint32_t x = 0;
    if (!body) return 0;
    for (int i = 0; i < EQ_TABLE_BODY; i++)
        x ^= (uint32_t)body[i] << ((i % 4) * 8);
    return x;
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void eq_table_seal(const uint8_t body[EQ_TABLE_BODY],
                   uint8_t sealed[EQ_TABLE_SEALED]) {
    if (!sealed) return;
    if (body) memcpy(sealed, body, EQ_TABLE_BODY);
    else memset(sealed, 0, EQ_TABLE_BODY);
    put_le32(sealed + EQ_TABLE_BODY, eq_table_sum(sealed));
    put_le32(sealed + EQ_TABLE_BODY + 4, eq_table_xor(sealed));
}

int eq_table_verify(const uint8_t sealed[EQ_TABLE_SEALED]) {
    if (!sealed) return 0;
    return get_le32(sealed + EQ_TABLE_BODY) == eq_table_sum(sealed) &&
           get_le32(sealed + EQ_TABLE_BODY + 4) == eq_table_xor(sealed);
}

static void write_half(uint8_t half[EQ_TABLE_HALF],
                       const EqCoef c[EQ_BANDS]) {
    memset(half, 0, EQ_TABLE_HALF);
    for (int b = 0; b < EQ_BANDS; b++) {
        const long long words[5] = {
            eq_q37(c[b].b0), eq_q37(c[b].b1), eq_q37(c[b].b2),
            eq_q37(-c[b].a1), eq_q37(-c[b].a2),
        };
        for (int k = 0; k < 5; k++)
            eq_table_word_write(half + (b * 5 + k) * 5, words[k]);
    }
}

void eq_table_identity(uint8_t body[EQ_TABLE_BODY]) {
    if (!body) return;
    for (int h = 0; h < 2; h++) {
        uint8_t *half = body + h * EQ_TABLE_HALF;
        memset(half, 0, EQ_TABLE_HALF);
        for (int b = 0; b < EQ_BANDS; b++)
            eq_table_word_write(half + (b * 5) * 5, eq_q37(1.0));
    }
}

int eq_table_is_identity(const uint8_t body[EQ_TABLE_BODY]) {
    if (!body) return 0;
    for (int h = 0; h < 2; h++) {
        const uint8_t *half = body + h * EQ_TABLE_HALF;
        for (int b = 0; b < EQ_BANDS; b++) {
            const uint8_t *w = half + (b * 5) * 5;
            if (eq_table_word_read(w) != eq_q37(1.0)) return 0;
            for (int k = 1; k < 5; k++)
                if (eq_table_word_read(w + k * 5) != 0) return 0;
        }
        for (int k = 25; k < EQ_TABLE_WORDS; k++)
            if (eq_table_word_read(half + k * 5) != 0) return 0;
    }
    return 1;
}

int eq_table_decode_half(const uint8_t half[EQ_TABLE_HALF],
                         EqCoef out[EQ_BANDS]) {
    if (!half || !out) return -1;
    for (int b = 0; b < EQ_BANDS; b++) {
        const uint8_t *w = half + (b * 5) * 5;
        out[b].b0 = (double)eq_table_word_read(w) / (double)EQ_Q37_SCALE;
        out[b].b1 = (double)eq_table_word_read(w + 5) / (double)EQ_Q37_SCALE;
        out[b].b2 = (double)eq_table_word_read(w + 10) / (double)EQ_Q37_SCALE;
        /* Wire stores -a1,-a2; recover the normalized denominator. */
        out[b].a1 = -(double)eq_table_word_read(w + 15) /
                    (double)EQ_Q37_SCALE;
        out[b].a2 = -(double)eq_table_word_read(w + 20) /
                    (double)EQ_Q37_SCALE;
    }
    return 0;
}

int eq_table_build(const EqState *st, EqFamily family,
                   uint8_t body[EQ_TABLE_BODY], EqTableInfo *info,
                   char *err, size_t errn) {
    if (!st || !body) {
        set_error(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    if (family != EQ_FAMILY_44K1 && family != EQ_FAMILY_48K) {
        set_error(err, errn, "@i18n:EQ_FAM_UNKNOWN");
        return -1;
    }

    EqState copy = *st;
    copy.family = family;
    EqChain chain;
    eq_compute_chain(&copy, &chain);

    if (eq_validate(&copy, &chain, err, errn)) return -1;

    EqCoef c[EQ_BANDS];
    for (int i = 0; i < EQ_BANDS; i++) {
        const EqBand *b = &st->band[i];
        /* Shelves/peaks at exactly 0 dB are algebraically identity but still
         * carry canceling b1/b2 terms.  Normalize them to a clean identity so
         * the table has fewer nonzero Q37 words.  Notch/all-pass ignore gain
         * and must keep their coefficients. */
        int flat = (b->type == EQ_TYPE_LS || b->type == EQ_TYPE_PK ||
                    b->type == EQ_TYPE_HS) && fabs(b->gain) < 1e-9;
        c[i] = (b->on && !flat) ? chain.coef[i] : kIdentity;
    }

    /* The preamp is a global numerator gain.  Fold it into the first enabled
     * band; with all bands off, band 1 still has to carry it so that "flat"
     * really is the configured headroom rather than unity. */
    int carrier = 0;
    for (int i = 0; i < EQ_BANDS; i++) {
        if (st->band[i].on) {
            carrier = i;
            break;
        }
    }
    double gain = pow(10.0, chain.preamp / 20.0);
    if (!isfinite(gain) || gain <= 0.0) {
        set_error(err, errn, "@i18n:EQ_PREAMP_INVALID");
        return -1;
    }
    c[carrier].b0 *= gain;
    c[carrier].b1 *= gain;
    c[carrier].b2 *= gain;

    if (!coefs_encodable(c)) {
        /* Defensive path for a future positive preamp: distribute the gain
         * across all five numerators so no single coefficient overflows. */
        for (int i = 0; i < EQ_BANDS; i++)
            c[i] = st->band[i].on ? chain.coef[i] : kIdentity;
        double k = pow(gain, 1.0 / (double)EQ_BANDS);
        for (int i = 0; i < EQ_BANDS; i++) {
            c[i].b0 *= k;
            c[i].b1 *= k;
            c[i].b2 *= k;
        }
        if (!coefs_encodable(c)) {
            set_error(err, errn, "@i18n:EQ_PREAMP_Q37");
            return -1;
        }
    }

    uint8_t half[EQ_TABLE_HALF];
    write_half(half, c);
    memcpy(body, half, EQ_TABLE_HALF);
    memcpy(body + EQ_TABLE_HALF, half, EQ_TABLE_HALF);

    if (info) {
        info->family = family;
        info->fs = chain.fs;
        info->preamp_db = chain.preamp;
        info->peak_db = chain.peak;
        info->enabled_count = chain.enabled_count;
    }
    return 0;
}

int eq_table_build_current(const EqState *st, uint8_t body[EQ_TABLE_BODY],
                           EqTableInfo *info, char *err, size_t errn) {
    if (!st) {
        set_error(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    return eq_table_build(st, st->family, body, info, err, errn);
}
