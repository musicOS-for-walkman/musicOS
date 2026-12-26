/* volume_cal_test.c - host unit test for the volume-step calibration table.
 *
 *   make volume-cal-test
 */
#define _GNU_SOURCE
#include "daemon/audio/volume_cal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

#define CHECK_NEAR(a, b, eps) do { \
    double _a = (a), _b = (b); \
    if (fabs(_a - _b) > (eps)) { \
        fprintf(stderr, "FAIL %s:%d: %.6f != %.6f\n", __FILE__, __LINE__, \
                _a, _b); \
        g_fail++; \
    } \
} while (0)

int main(void) {
    char dir[] = "/tmp/musicos-vcal-XXXXXX";
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 1;
    }
    char db_path[512];
    snprintf(db_path, sizeof(db_path), "%s/library.db", dir);
    setenv("MUSICOS_DB_PATH", db_path, 1);

    const double deltas[VOLUME_CAL_ANCHOR_COUNT] = { 10.0, 10.0, 10.0, 10.0 };
    VolumeCalCurve c;
    CHECK(volume_cal_build(deltas, VOLUME_CAL_ANCHOR_COUNT,
                           VOLUME_CAL_ANCHOR_BASE, VOLUME_CAL_ANCHOR_STEP,
                           &c) == 0);
    CHECK(volume_cal_curve_valid(&c));
    CHECK_NEAR(c.db[40], 0.0, 1e-9);
    CHECK_NEAR(c.db[60], 10.0, 1e-9);
    CHECK_NEAR(c.db[80], 20.0, 1e-9);
    CHECK_NEAR(c.db[100], 30.0, 1e-9);
    CHECK_NEAR(c.db[120], 40.0, 1e-9);
    /* Extrapolated below the first anchor: 0.5 dB per step. */
    CHECK_NEAR(c.db[20], -10.0, 1e-9);
    CHECK_NEAR(c.db[0], -20.0, 1e-9);

    int steps = -1;
    /* trim_steps() reads the saved curve, so nothing is available yet. */
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_SE_LG, 80, -10.0, &steps) == -1);

    CHECK(volume_cal_save(VOLUME_CAL_ROUTE_SE_LG, &c) == 0);
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_SE_LG, 80, -10.0, &steps) == 0);
    CHECK(steps == 20);
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_SE_LG, 80, 0.0, &steps) == 0);
    CHECK(steps == 0);
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_SE_LG, 80, 1.0, &steps) == -1);
    /* No BTL curve yet. */
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_BTL_50, 80, -6.0, &steps) == -1);
    VolumeCalCurve loaded;
    CHECK(volume_cal_load(VOLUME_CAL_ROUTE_SE_LG, &loaded) == 0);
    CHECK(loaded.valid);
    CHECK(loaded.ref_step == VOLUME_CAL_ANCHOR_BASE);
    for (int i = 0; i < VOLUME_CAL_POINTS; i++)
        CHECK_NEAR(loaded.db[i], c.db[i], 1e-5);
    CHECK(volume_cal_saved_count() == 1);

    /* A loaded curve must produce the same trim. */
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_SE_LG, 80, -10.0, &steps) == 0);
    CHECK(steps == 20);

    /* Low-volume request that the table cannot reach: clamp to step 0. */
    CHECK(volume_cal_trim_steps(VOLUME_CAL_ROUTE_SE_LG, 20, -40.0, &steps) == 0);
    CHECK(steps == 20);

    /* UI 0..100 and raw 0..120 are different axes. */
    CHECK(volume_cal_ui_to_raw(0) == 0);
    CHECK(volume_cal_ui_to_raw(40) == 40);
    CHECK(volume_cal_ui_to_raw(60) == 60);
    CHECK(volume_cal_ui_to_raw(120) == 120);
    CHECK(volume_cal_ui_to_raw(121) == 120);
    CHECK(volume_cal_raw_to_ui(0) == 0);
    CHECK(volume_cal_raw_to_ui(40) == 40);
    CHECK(volume_cal_raw_to_ui(60) == 60);
    CHECK(volume_cal_raw_to_ui(120) == 120);

    /* ALSA `Master` is 0..100 %, the raw axis is 0..120: the pre-0083 build
     * wrote 35 % for the volume that ADR-0083 migrated to raw 42, so the
     * mapping must reproduce that instead of feeding it the raw number. */
    CHECK(volume_cal_master_pct(0) == 0);
    CHECK(volume_cal_master_pct(1) == 1);
    CHECK(volume_cal_master_pct(42) == 35);
    CHECK(volume_cal_master_pct(48) == 40);
    CHECK(volume_cal_master_pct(60) == 50);
    CHECK(volume_cal_master_pct(100) == 83);
    CHECK(volume_cal_master_pct(120) == 100);
    /* Clamped, never above 100 %. */
    CHECK(volume_cal_master_pct(121) == 100);
    CHECK(volume_cal_master_pct(-5) == 0);

    int ui_steps = -1;
    CHECK(volume_cal_trim_steps_ui(VOLUME_CAL_ROUTE_SE_LG, 60, -10.0,
                                   &ui_steps) == 0);
    CHECK(ui_steps == 20); /* raw 60 - 10 dB -> raw 40 */
    printf("axis tests ok\n");

    char cal_path[600];
    snprintf(cal_path, sizeof(cal_path), "%s/volume_cal_se_lg.conf", dir);
    unlink(cal_path);
    rmdir(dir);

    if (g_fail) {
        fprintf(stderr, "volume_cal_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("volume_cal_test: PASS\n");
    return 0;
}
