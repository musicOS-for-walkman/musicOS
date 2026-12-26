/* eq_table.h - pure CXD3778GF tone-table builder (no /proc, no ALSA).
 *
 * The codec stores one 320-byte table per chunk, made of two identical
 * 160-byte halves.  Each half is 32 big-endian 40-bit Q37 words; the first
 * 25 words are five biquads in wire order b0,b1,b2,-a1,-a2 and the last seven
 * are zero.  This module turns an EqState into that body, folds the preamp
 * into a numerator, and appends the 8-byte Sony checksum.  It never opens a
 * device; the backend is responsible for writing and reading back the table.
 */
#ifndef PLAYER_EQ_TABLE_H
#define PLAYER_EQ_TABLE_H

#include "shared/wire/eq_math.h"

#include <stddef.h>
#include <stdint.h>

#define EQ_TABLE_HALF   160
#define EQ_TABLE_BODY   320
#define EQ_TABLE_SEALED 328
#define EQ_TABLE_WORDS  32

typedef struct {
    EqFamily family;
    double fs;
    double preamp_db;
    double peak_db;
    int enabled_count;
} EqTableInfo;

/* Build a 320-byte body for `family`.  Returns 0 on success; on failure writes
 * a human-readable reason to err and leaves body unspecified.  The preamp is
 * folded into the first enabled band's numerator (or band 1 when all bands are
 * off), so the table response already includes the global gain. */
int eq_table_build(const EqState *st, EqFamily family,
                   uint8_t body[EQ_TABLE_BODY], EqTableInfo *info,
                   char *err, size_t errn);
int eq_table_build_current(const EqState *st, uint8_t body[EQ_TABLE_BODY],
                           EqTableInfo *info, char *err, size_t errn);

/* Append the 8-byte Sony checksum (sum + xor, little-endian). */
void eq_table_seal(const uint8_t body[EQ_TABLE_BODY],
                   uint8_t sealed[EQ_TABLE_SEALED]);
int  eq_table_verify(const uint8_t sealed[EQ_TABLE_SEALED]);

/* Identity table: every band b0=1.0, all other coefficients zero.  This is
 * the "no stock backup" restore value; all-zero bytes would mute the codec. */
void eq_table_identity(uint8_t body[EQ_TABLE_BODY]);
int  eq_table_is_identity(const uint8_t body[EQ_TABLE_BODY]);

/* Decode one 160-byte half (for read-back/verification/tests). */
int eq_table_decode_half(const uint8_t half[EQ_TABLE_HALF],
                         EqCoef out[EQ_BANDS]);

/* 40-bit signed two's-complement helpers, exposed for tests. */
void      eq_table_word_write(uint8_t out[5], long long v);
long long eq_table_word_read(const uint8_t in[5]);

uint32_t eq_table_sum(const uint8_t body[EQ_TABLE_BODY]);
uint32_t eq_table_xor(const uint8_t body[EQ_TABLE_BODY]);

#endif /* PLAYER_EQ_TABLE_H */
