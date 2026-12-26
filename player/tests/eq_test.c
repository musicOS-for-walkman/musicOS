#define _GNU_SOURCE
/* eq_test.c - host unit test for the EQ display model.
 *
 *   make eq-test && ./eq_test
 *
 * No LVGL, no ALSA, no hardware: this checks the port of the prototype's
 * biquad/Q37/preset math that the native UI draws from.
 */
#include "shared/wire/eq_math.h"
#include "daemon/eq/eq_table.h"
#include "daemon/eq/eq_backend.h"
#include "shared/eq_profile.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                \
    do {                                                                     \
        double _a = (a), _b = (b);                                           \
        if (fabs(_a - _b) > (eps)) {                                         \
            printf("FAIL %s:%d: %s=%.9f want %.9f\n", __FILE__, __LINE__,    \
                   #a, _a, _b);                                              \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static void test_flat_identity(void) {
    EqState st;
    EqChain chain;
    eq_state_init(&st);
    eq_compute_chain(&st, &chain);
    CHECK(chain.fs == 176400.0);
    CHECK(chain.enabled_count == 5);
    /* Auto preamp keeps 1 dB of safety headroom; a flat curve sits at -1 dB. */
    CHECK_NEAR(chain.preamp, -1.0, 1e-9);
    CHECK_NEAR(chain.peak, -1.0, 1e-6);
    for (int i = 0; i < EQ_GRID_N; i++)
        CHECK_NEAR(chain.combined[i], -1.0, 1e-6);
    for (int b = 0; b < EQ_BANDS; b++) {
        CHECK(eq_is_stable(&chain.coef[b]));
        CHECK(eq_is_encodable(&chain.coef[b]));
    }
}

static void test_preset_and_knobs(void) {
    EqState st;
    eq_state_init(&st);
    CHECK(eq_active_preset(&st) == EQ_PRESET_FLAT);

    eq_set_knob(&st, 0, 4.0);
    CHECK_NEAR(st.band[0].gain, 4.0, 1e-9);
    CHECK_NEAR(st.band[1].gain, 2.0, 1e-9);
    CHECK(st.dirty == 1);
    CHECK(eq_active_preset(&st) == -1);

    eq_apply_preset(&st, EQ_PRESET_VOCAL);
    CHECK_NEAR(eq_knob_value(&st, 0), -1.0, 1e-9);
    CHECK_NEAR(eq_knob_value(&st, 1), 2.5, 1e-9);
    CHECK_NEAR(eq_knob_value(&st, 2), 1.0, 1e-9);
    CHECK(eq_active_preset(&st) == EQ_PRESET_VOCAL);
    /* The macro mapping: band 2 follows bass at 0.5x, band 4 follows treble. */
    CHECK_NEAR(st.band[1].gain, -0.5, 1e-9);
    CHECK_NEAR(st.band[3].gain, 0.5, 1e-9);

    eq_reset_flat(&st);
    CHECK(eq_active_preset(&st) == EQ_PRESET_FLAT);
}

static void test_auto_preamp(void) {
    EqState st;
    EqChain chain;
    eq_state_init(&st);
    st.band[0].gain = 12.0;
    eq_compute_chain(&st, &chain);
    CHECK(chain.raw_peak > 0.0);
    CHECK_NEAR(chain.preamp, -1.0 - chain.raw_peak, 1e-9);
    CHECK(chain.peak <= -1.0 + 1e-6);

    st.preamp_auto = 0;
    st.preamp_manual = -6.0;
    eq_compute_chain(&st, &chain);
    CHECK_NEAR(chain.preamp, -6.0, 1e-9);
    CHECK_NEAR(chain.peak, chain.raw_peak - 6.0, 1e-6);
}

static void test_family(void) {
    EqState st;
    EqChain a, b;
    eq_state_init(&st);
    st.band[0].gain = 6.0;
    eq_compute_chain(&st, &a);
    st.family = EQ_FAMILY_48K;
    eq_compute_chain(&st, &b);
    CHECK(a.fs == 176400.0);
    CHECK(b.fs == 192000.0);
    /* The same shelf at a different tone clock has a different shape (the
     * difference is small at this gain but must not be identical). */
    CHECK(fabs(a.combined[60] - b.combined[60]) > 1e-7);
}

static void test_q37_encoding(void) {
    CHECK(eq_q37(1.0) == 137438953472LL);
    CHECK(eq_q37(-1.0) == -137438953472LL);
    CHECK(eq_q37(0.5) == 68719476736LL);

    char hex[11];
    eq_hex40(eq_q37(0.5), hex);
    CHECK(strcmp(hex, "1000000000") == 0);
    eq_hex40(eq_q37(-0.5), hex);
    CHECK(strcmp(hex, "F000000000") == 0);
}

static void test_stability_refusal(void) {
    EqState st;
    EqChain chain;
    EqCoef c;
    char why[160];

    eq_state_init(&st);
    eq_compute_chain(&st, &chain);
    CHECK(eq_validate(&st, &chain, why, sizeof(why)) == NULL);

    /* A second-order section with a pole outside the unit circle must be
     * rejected by the inspector/validation path. */
    memset(&c, 0, sizeof(c));
    c.b0 = 1.0;
    c.a1 = -2.4;
    c.a2 = 1.5;
    CHECK(!eq_is_stable(&c));

    c.a1 = 0.0;
    c.a2 = 0.0;
    c.b0 = 0.0;
    CHECK(eq_is_stable(&c));
    CHECK(eq_is_encodable(&c));
}

static void test_formatting(void) {
    char buf[32];
    eq_fmt_hz(20.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "20 Hz") == 0);
    eq_fmt_hz(250.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "250 Hz") == 0);
    eq_fmt_hz(1000.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "1 kHz") == 0);
    eq_fmt_hz(1100.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "1.1 kHz") == 0);
    eq_fmt_hz(10500.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "10.5 kHz") == 0);
    eq_fmt_hz(12000.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "12 kHz") == 0);

    eq_fmt_db(4.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "+4.0") == 0);
    eq_fmt_db(-2.25, buf, sizeof(buf));
    CHECK(strcmp(buf, "-2.2") == 0 || strcmp(buf, "-2.3") == 0);
    eq_fmt_db(0.0, buf, sizeof(buf));
    CHECK(strcmp(buf, "0.0") == 0);
}


static double decoded_response(const EqCoef c[EQ_BANDS], double f, double fs) {
    double sum = 0.0;
    for (int b = 0; b < EQ_BANDS; b++)
        sum += eq_response_db(&c[b], f, fs);
    return sum;
}

static void test_table_identity(void) {
    uint8_t body[EQ_TABLE_BODY], sealed[EQ_TABLE_SEALED];
    EqCoef c[EQ_BANDS];
    eq_table_identity(body);
    CHECK(eq_table_is_identity(body));
    for (int h = 0; h < 2; h++) {
        const uint8_t *half = body + h * EQ_TABLE_HALF;
        for (int b = 0; b < EQ_BANDS; b++) {
            const uint8_t *w = half + (b * 5) * 5;
            CHECK(eq_table_word_read(w) == eq_q37(1.0));
            for (int k = 1; k < 5; k++)
                CHECK(eq_table_word_read(w + k * 5) == 0);
        }
        for (int k = 25; k < EQ_TABLE_WORDS; k++)
            CHECK(eq_table_word_read(half + k * 5) == 0);
    }
    eq_table_seal(body, sealed);
    CHECK(eq_table_verify(sealed));
    CHECK(eq_table_decode_half(body, c) == 0);
    for (int b = 0; b < EQ_BANDS; b++) {
        CHECK_NEAR(c[b].b0, 1.0, 1e-12);
        CHECK_NEAR(c[b].b1, 0.0, 1e-12);
        CHECK_NEAR(c[b].a1, 0.0, 1e-12);
    }
}

static void test_table_flat_preamp(void) {
    EqState st;
    uint8_t body[EQ_TABLE_BODY];
    EqTableInfo info;
    EqCoef c[EQ_BANDS];
    char why[160];
    eq_state_init(&st);
    CHECK(eq_table_build_current(&st, body, &info, why, sizeof(why)) == 0);
    CHECK(info.family == EQ_FAMILY_44K1);
    CHECK_NEAR(info.fs, 176400.0, 1e-9);
    CHECK_NEAR(info.preamp_db, -1.0, 1e-9);
    CHECK(info.enabled_count == EQ_BANDS);
    CHECK(memcmp(body, body + EQ_TABLE_HALF, EQ_TABLE_HALF) == 0);

    double gain = pow(10.0, -1.0 / 20.0);
    CHECK(eq_table_word_read(body) == eq_q37(gain));
    CHECK(eq_table_word_read(body + 5) == 0);
    CHECK(eq_table_word_read(body + 10) == 0);
    for (int b = 1; b < EQ_BANDS; b++)
        CHECK(eq_table_word_read(body + (b * 5) * 5) == eq_q37(1.0));

    CHECK(eq_table_decode_half(body, c) == 0);
    CHECK_NEAR(decoded_response(c, 1000.0, info.fs), -1.0, 0.02);
}

static void test_table_demo_and_family(void) {
    EqState st;
    EqChain ch;
    uint8_t b44[EQ_TABLE_BODY], b48[EQ_TABLE_BODY];
    EqTableInfo i44, i48;
    EqCoef c[EQ_BANDS];
    char why[160];
    eq_state_init(&st);
    eq_state_demo(&st);
    CHECK(eq_table_build_current(&st, b44, &i44, why, sizeof(why)) == 0);
    st.family = EQ_FAMILY_48K;
    CHECK(eq_table_build_current(&st, b48, &i48, why, sizeof(why)) == 0);
    CHECK(i48.family == EQ_FAMILY_48K);
    CHECK_NEAR(i48.fs, 192000.0, 1e-9);
    CHECK(memcmp(b44, b48, EQ_TABLE_BODY) != 0);
    CHECK(memcmp(b44, b44 + EQ_TABLE_HALF, EQ_TABLE_HALF) == 0);

    /* Quantized response must match the ideal chain + preamp over the grid. */
    eq_compute_chain(&st, &ch);
    CHECK(eq_table_decode_half(b48, c) == 0);
    for (int i = 0; i < EQ_GRID_N; i++) {
        double f = 20.0 * pow(1000.0, (double)i / (EQ_GRID_N - 1));
        CHECK_NEAR(decoded_response(c, f, i48.fs), ch.combined[i], 0.02);
    }

    /* Trailing words are reserved and must stay zero. */
    for (int h = 0; h < 2; h++)
        for (int k = 25; k < EQ_TABLE_WORDS; k++)
            CHECK(eq_table_word_read(b44 + h * EQ_TABLE_HALF + k * 5) == 0);
}

static void test_table_disabled_and_all_off(void) {
    EqState st;
    uint8_t body[EQ_TABLE_BODY];
    EqCoef c[EQ_BANDS];
    EqTableInfo info;
    char why[160];
    eq_state_init(&st);
    st.band[2].on = 0;
    CHECK(eq_table_build_current(&st, body, &info, why, sizeof(why)) == 0);
    CHECK(info.enabled_count == EQ_BANDS - 1);
    CHECK(eq_table_decode_half(body, c) == 0);
    CHECK_NEAR(c[2].b0, 1.0, 1e-12);
    CHECK_NEAR(c[2].b1, 0.0, 1e-12);
    CHECK_NEAR(c[2].a1, 0.0, 1e-12);

    for (int b = 0; b < EQ_BANDS; b++) st.band[b].on = 0;
    CHECK(eq_table_build_current(&st, body, &info, why, sizeof(why)) == 0);
    CHECK(info.enabled_count == 0);
    CHECK(eq_table_decode_half(body, c) == 0);
    /* All bands bypassed, but the -1 dB auto preamp still needs a carrier. */
    CHECK_NEAR(c[0].b0, pow(10.0, -1.0 / 20.0), 1e-9);
    for (int b = 1; b < EQ_BANDS; b++) {
        CHECK_NEAR(c[b].b0, 1.0, 1e-12);
        CHECK_NEAR(c[b].b1, 0.0, 1e-12);
    }
}

static void test_table_checksum_and_words(void) {
    uint8_t body[EQ_TABLE_BODY], sealed[EQ_TABLE_SEALED];
    eq_table_identity(body);
    eq_table_seal(body, sealed);
    CHECK(eq_table_verify(sealed));
    sealed[10] ^= 1;
    CHECK(!eq_table_verify(sealed));
    sealed[10] ^= 1;
    sealed[327] ^= 1;
    CHECK(!eq_table_verify(sealed));

    uint8_t w[5];
    const long long values[] = {0, 1, -1, eq_q37(0.5), -eq_q37(0.5),
                                (1LL << 39) - 1, -(1LL << 39)};
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        eq_table_word_write(w, values[i]);
        CHECK(eq_table_word_read(w) == values[i]);
    }
    eq_table_word_write(w, eq_q37(1.0));
    CHECK(w[0] == 0x20 && w[1] == 0 && w[2] == 0 && w[3] == 0 && w[4] == 0);
    eq_table_word_write(w, -eq_q37(1.0));
    CHECK(w[0] == 0xE0 && w[1] == 0 && w[2] == 0 && w[3] == 0 && w[4] == 0);
}

static void test_table_reject_clipping(void) {
    EqState st;
    uint8_t body[EQ_TABLE_BODY];
    char why[160] = "";
    eq_state_init(&st);
    st.band[0].gain = 12.0;
    st.preamp_auto = 0;
    st.preamp_manual = 0.0;
    CHECK(eq_table_build_current(&st, body, NULL, why, sizeof(why)) != 0);
    CHECK(why[0] != 0);
}


static int write_file(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    return ok ? 0 : -1;
}

static int read_file(const char *path, void *data, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t got = fread(data, 1, n, f);
    fclose(f);
    return got == n ? 0 : -1;
}

static void cleanup_backend_dir(const char *dir) {
    char p[512];
    snprintf(p, sizeof(p), "%s/sim_tct_sg", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/sim_tone_apply", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/stock_sg.bin", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/current.conf", dir);
    unlink(p);
    rmdir(dir);
}

static void test_backend_apply_restore(void) {
    char tmpl[] = "/tmp/eq-backend-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;

    char tct[512], stock_path[512];
    snprintf(tct, sizeof(tct), "%s/sim_tct_sg", dir);
    snprintf(stock_path, sizeof(stock_path), "%s/stock_sg.bin", dir);
    uint8_t stock[EQ_TABLE_BODY];
    for (int i = 0; i < EQ_TABLE_BODY; i++) stock[i] = (uint8_t)(0x11 + i);
    CHECK(write_file(tct, stock, sizeof(stock)) == 0);

    EqBackend *b = eq_backend_create(dir);
    CHECK(b != NULL);
    CHECK(eq_backend_available(b));
    CHECK(eq_backend_has_stock(b));
    CHECK(eq_backend_state(b) == EQ_BACKEND_READY);

    EqState st;
    char why[160];
    eq_state_demo(&st);
    CHECK(eq_backend_apply(b, &st, why, sizeof(why)) == 0);
    CHECK(eq_backend_state(b) == EQ_BACKEND_APPLIED);
    CHECK(eq_backend_last_table(b) != NULL);

    uint8_t sealed[EQ_TABLE_SEALED], back[EQ_TABLE_BODY];
    CHECK(read_file(tct, sealed, sizeof(sealed)) == 0);
    CHECK(eq_table_verify(sealed));
    CHECK(memcmp(sealed, eq_backend_last_table(b), sizeof(sealed)) == 0);
    CHECK(read_file(tct, back, sizeof(back)) == 0);
    CHECK(memcmp(back, sealed, sizeof(back)) == 0);

    CHECK(eq_backend_restore(b, why, sizeof(why)) == 0);
    CHECK(read_file(tct, back, sizeof(back)) == 0);
    CHECK(memcmp(back, stock, sizeof(back)) == 0);
    CHECK(read_file(stock_path, stock, sizeof(stock)) == 0);
    CHECK(memcmp(back, stock, sizeof(back)) == 0);

    eq_backend_destroy(b);
    cleanup_backend_dir(dir);
}

static void test_backend_identity_fallback(void) {
    char tmpl[] = "/tmp/eq-backend-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    char tct[512];
    snprintf(tct, sizeof(tct), "%s/sim_tct_sg", dir);

    EqBackend *b = eq_backend_create(dir);
    CHECK(b != NULL);
    CHECK(eq_backend_available(b));
    CHECK(!eq_backend_has_stock(b));

    EqState st;
    char why[160];
    eq_state_init(&st);
    CHECK(eq_backend_apply(b, &st, why, sizeof(why)) == 0);
    CHECK(eq_backend_restore(b, why, sizeof(why)) == 0);
    uint8_t back[EQ_TABLE_BODY];
    CHECK(read_file(tct, back, sizeof(back)) == 0);
    CHECK(eq_table_is_identity(back));
    CHECK(eq_backend_state(b) == EQ_BACKEND_APPLIED);

    eq_backend_destroy(b);
    cleanup_backend_dir(dir);
}

static void test_backend_refusal(void) {
    char tmpl[] = "/tmp/eq-backend-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    EqBackend *b = eq_backend_create(dir);
    CHECK(b != NULL);

    EqState st;
    char why[160] = "";
    eq_state_init(&st);
    st.band[0].gain = 12.0;
    st.preamp_auto = 0;
    st.preamp_manual = 0.0;
    CHECK(eq_backend_apply(b, &st, why, sizeof(why)) != 0);
    CHECK(why[0] != 0);
    CHECK(eq_backend_state(b) == EQ_BACKEND_ERROR);
    CHECK(eq_backend_last_table(b) == NULL);

    eq_backend_destroy(b);
    cleanup_backend_dir(dir);
}


static void test_profile_roundtrip(void) {
    char tmpl[] = "/tmp/eq-profile-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/current.conf", dir);

    EqState a;
    eq_state_init(&a);
    eq_state_demo(&a);
    a.view = EQ_VIEW_PRO;
    a.family = EQ_FAMILY_48K;
    a.preamp_auto = 0;
    a.preamp_manual = -6.5;
    a.band[2].on = 0;
    char why[160];
    CHECK(eq_profile_save(&a, dir, why, sizeof(why)) == 0);
    CHECK(access(path, F_OK) == 0);

    EqState b;
    eq_state_init(&b);
    CHECK(eq_profile_load(&b, dir, why, sizeof(why)) == 0);
    CHECK(b.view == EQ_VIEW_PRO);
    CHECK(b.family == EQ_FAMILY_48K);
    CHECK(b.preamp_auto == 0);
    CHECK_NEAR(b.preamp_manual, -6.5, 1e-4);
    for (int i = 0; i < EQ_BANDS; i++) {
        CHECK(b.band[i].type == a.band[i].type);
        CHECK_NEAR(b.band[i].fc, a.band[i].fc, 1e-3);
        CHECK_NEAR(b.band[i].q, a.band[i].q, 1e-3);
        CHECK_NEAR(b.band[i].gain, a.band[i].gain, 1e-3);
        CHECK(b.band[i].on == a.band[i].on);
    }
    CHECK(b.dirty == 0);

    /* Missing file is not an error; invalid version leaves the state alone. */
    char empty[] = "/tmp/eq-profile-empty-XXXXXX";
    char *edir = mkdtemp(empty);
    CHECK(edir != NULL);
    if (edir) {
        CHECK(eq_profile_load(&b, edir, why, sizeof(why)) == 1);
        rmdir(edir);
    }
    CHECK(write_file(path, "version=2\n", 10) == 0);
    double keep = b.band[0].fc;
    CHECK(eq_profile_load(&b, dir, why, sizeof(why)) == -1);
    CHECK_NEAR(b.band[0].fc, keep, 1e-9);

    unlink(path);
    rmdir(dir);
}



static void remove_profile_tree(const char *dir) {
    char pdir[512];
    snprintf(pdir, sizeof(pdir), "%s/profiles", dir);
    DIR *d = opendir(pdir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char p[1024];
            snprintf(p, sizeof(p), "%s/%s", pdir, de->d_name);
            unlink(p);
        }
        closedir(d);
    }
    rmdir(pdir);
    char cur[512];
    snprintf(cur, sizeof(cur), "%s/current.conf", dir);
    unlink(cur);
    char act[512];
    snprintf(act, sizeof(act), "%s/active.conf", dir);
    unlink(act);
    rmdir(dir);
}

static void test_profile_store(void) {
    char tmpl[] = "/tmp/eq-profiles-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    char why[160];
    char id[16];
    char name[EQ_PROFILE_NAME_MAX + 1];

    EqState a;
    eq_state_init(&a);
    eq_state_demo(&a);
    a.band[0].gain = 4.5;

    CHECK(eq_profile_store_save_as(&a, dir, "HD 600", id, sizeof(id), why,
                                   sizeof(why)) == 0);
    CHECK(!strcmp(id, "p0001"));
    CHECK(eq_profile_store_active_load(dir, id, sizeof(id), name,
                                       sizeof(name)) == 0);
    CHECK(!strcmp(id, "p0001"));
    CHECK(!strcmp(name, "HD 600"));

    EqProfileInfo list[EQ_PROFILE_MAX];
    int count = 0;
    CHECK(eq_profile_store_list(dir, list, EQ_PROFILE_MAX, &count, why,
                                sizeof(why)) == 0);
    CHECK(count == 1);
    CHECK(!strcmp(list[0].name, "HD 600"));
    CHECK(list[0].enabled == 5);

    /* Duplicate names are rejected case-insensitively. */
    CHECK(eq_profile_store_save_as(&a, dir, "hd 600", id, sizeof(id), why,
                                   sizeof(why)) != 0);
    CHECK(strstr(why, "EQ_PROF_DUP") != NULL);
    CHECK(eq_profile_store_save_as(&a, dir, "WF-1000XM5", id, sizeof(id), why,
                                   sizeof(why)) == 0);
    CHECK(!strcmp(id, "p0002"));

    /* Update keeps the name; load returns the new gain. */
    a.band[0].gain = -2.0;
    CHECK(eq_profile_store_update(&a, dir, "p0001", why, sizeof(why)) == 0);
    EqState b;
    CHECK(eq_profile_store_load(&b, dir, "p0001", why, sizeof(why)) == 0);
    CHECK_NEAR(b.band[0].gain, -2.0, 1e-4);

    /* Rename updates the active pointer's display name (p0002 is active). */
    CHECK(eq_profile_store_rename(dir, "p0002", "HD 660S", why,
                                  sizeof(why)) == 0);
    CHECK(eq_profile_store_active_load(dir, id, sizeof(id), name,
                                       sizeof(name)) == 0);
    CHECK(!strcmp(name, "HD 660S"));
    CHECK(eq_profile_store_rename(dir, "p0002", "hd 600", why,
                                  sizeof(why)) != 0);

    /* Names with '=' survive the line format. */
    CHECK(eq_profile_store_rename(dir, "p0002", "A=B", why, sizeof(why)) == 0);
    CHECK(eq_profile_store_active_load(dir, id, sizeof(id), name,
                                       sizeof(name)) == 0);
    CHECK(!strcmp(name, "A=B"));

    /* Invalid names never reach the filesystem. */
    CHECK(eq_profile_store_save_as(&a, dir, "", id, sizeof(id), why,
                                   sizeof(why)) != 0);
    CHECK(eq_profile_store_save_as(&a, dir,
                                   "1234567890123456789012345", id, sizeof(id),
                                   why, sizeof(why)) != 0);
    CHECK(eq_profile_store_save_as(&a, dir, "bad\nname", id, sizeof(id), why,
                                   sizeof(why)) != 0);

    /* A corrupt file is skipped, not fatal. */
    char bad[640];
    snprintf(bad, sizeof(bad), "%s/profiles/p0003.conf", dir);
    CHECK(write_file(bad, "version=2\n", 10) == 0);
    CHECK(eq_profile_store_list(dir, list, EQ_PROFILE_MAX, &count, why,
                                sizeof(why)) == 0);
    CHECK(count == 2);
    CHECK(eq_profile_store_load(&b, dir, "p0003", why, sizeof(why)) == -1);

    /* Deleting a non-active profile keeps active.conf. */
    CHECK(eq_profile_store_delete(dir, "p0001", why, sizeof(why)) == 0);
    CHECK(eq_profile_store_active_load(dir, id, sizeof(id), name,
                                       sizeof(name)) == 0);
    CHECK(eq_profile_store_delete(dir, "p0001", why, sizeof(why)) != 0);
    CHECK(eq_profile_store_load(&b, dir, "p0001", why, sizeof(why)) == 1);

    /* Deleting the active profile clears active.conf. */
    CHECK(eq_profile_store_delete(dir, "p0002", why, sizeof(why)) == 0);
    CHECK(eq_profile_store_active_load(dir, id, sizeof(id), name,
                                       sizeof(name)) == 1);

    remove_profile_tree(dir);
}

typedef struct {
    int enters;
    int leaves;
} GateProbe;

static int fail_gate(void *ctx, int enter, char *err, size_t errn) {
    (void)ctx;
    (void)enter;
    if (err && errn) snprintf(err, errn, "gate refused");
    return -1;
}

static int test_gate(void *ctx, int enter, char *err, size_t errn) {
    GateProbe *p = ctx;
    (void)err;
    (void)errn;
    if (enter) p->enters++;
    else p->leaves++;
    return 0;
}

static int wait_worker(EqBackend *b, int *ok, char *msg, size_t msgn) {
    for (int i = 0; i < 200; i++) {
        if (eq_backend_poll(b, ok, msg, msgn)) return 1;
        usleep(2000);
    }
    return 0;
}

static void test_backend_worker(void) {
    char tmpl[] = "/tmp/eq-backend-worker-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    EqBackend *b = eq_backend_create(dir);
    CHECK(b != NULL);
    GateProbe probe = {0, 0};
    eq_backend_set_gate(b, test_gate, &probe);
    CHECK(eq_backend_start(b) == 0);

    EqState st;
    char why[256];
    int ok = 0;
    eq_state_demo(&st);
    CHECK(eq_backend_submit(b, &st) == 0);
    CHECK(wait_worker(b, &ok, why, sizeof(why)));
    CHECK(ok == 1);
    CHECK(probe.enters == 1 && probe.leaves == 1);
    CHECK(eq_backend_state(b) == EQ_BACKEND_APPLIED);

    char profile[512];
    snprintf(profile, sizeof(profile), "%s/current.conf", dir);
    CHECK(access(profile, F_OK) == 0);

    EqBackend *bad = eq_backend_create(dir);
    CHECK(bad != NULL);
    eq_backend_set_gate(bad, fail_gate, NULL);
    CHECK(eq_backend_start(bad) == 0);
    ok = 1;
    CHECK(eq_backend_submit(bad, &st) == 0);
    CHECK(wait_worker(bad, &ok, why, sizeof(why)));
    CHECK(ok == 0);
    CHECK(why[0] != 0);

    eq_backend_stop(b);
    eq_backend_destroy(b);
    eq_backend_destroy(bad);
    cleanup_backend_dir(dir);
}

int main(void) {
    test_flat_identity();
    test_preset_and_knobs();
    test_auto_preamp();
    test_family();
    test_q37_encoding();
    test_stability_refusal();
    test_formatting();
    test_table_identity();
    test_table_flat_preamp();
    test_table_demo_and_family();
    test_table_disabled_and_all_off();
    test_table_checksum_and_words();
    test_table_reject_clipping();
    test_backend_apply_restore();
    test_backend_identity_fallback();
    test_backend_refusal();
    test_profile_roundtrip();
    test_profile_store();
    test_backend_worker();
    if (g_failures) {
        printf("eq_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("eq_test: PASS\n");
    return 0;
}
