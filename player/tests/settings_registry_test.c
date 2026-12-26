/* settings_registry_test.c - the declarative settings registry contract
 * (core/settings.h, ADR-0098 Phase 1).
 *
 * The registry is what a second frontend renders a settings screen from, so
 * the tests pin down the parts a generic UI relies on: key lookup, type
 * validation, the get/set dispatch and the failure codes (0 = rejected,
 * -1 = write failed).
 *
 *   make settings-test && ./settings_test
 */
#include "daemon/core/settings.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

/* Fake device state the descriptors read and write. */
static int g_bool;
static int g_int = 5;
static int g_enum = -14;
static int g_set_fails;
static int g_set_rejects;

static int fake_get_bool(void *ctx) { (void)ctx; return g_bool; }
static int fake_set_bool(void *ctx, int v) {
    (void)ctx;
    if (g_set_fails) return -1;
    if (g_set_rejects) return 0;
    g_bool = v;
    return 1;
}
static int fake_get_int(void *ctx) { (void)ctx; return g_int; }
static int fake_set_int(void *ctx, int v) { (void)ctx; g_int = v; return 1; }
static int fake_get_enum(void *ctx) { (void)ctx; return g_enum; }
static int fake_set_enum(void *ctx, int v) { (void)ctx; g_enum = v; return 1; }

static const int k_values[] = { 0, -16, -14, -12 };
static const char *const k_labels[] = { "off", "-16", "-14", "-12" };

int main(void) {
    static const CoreSetting bool_row = {
        "播放", "playback.persist", "persist",
        SETTINGS_BOOL, 0, 1, NULL, NULL, 0,
        fake_get_bool, fake_set_bool, NULL,
    };
    static const CoreSetting int_row = {
        "声音", "sound.volume_step", "step",
        SETTINGS_INT, 1, 10, NULL, NULL, 0,
        fake_get_int, fake_set_int, NULL,
    };
    static const CoreSetting enum_row = {
        "声音", "sound.loudness_target.player", "target",
        SETTINGS_ENUM_INT, -16, 0, k_values, k_labels, 4,
        fake_get_enum, fake_set_enum, NULL,
    };
    static const CoreSetting getterless = {
        "测试", "test.write_only", "write only",
        SETTINGS_BOOL, 0, 1, NULL, NULL, 0, NULL, fake_set_bool, NULL,
    };

    core_settings_reset();
    CHECK(core_settings_count() == 0);
    CHECK(core_settings_find("playback.persist") == NULL);

    CHECK(core_settings_add(&bool_row) == 1);
    CHECK(core_settings_add(&int_row) == 1);
    CHECK(core_settings_add(&enum_row) == 1);
    CHECK(core_settings_add(&getterless) == 1);
    CHECK(core_settings_count() == 4);
    CHECK(core_settings_at(0) == &bool_row);
    CHECK(core_settings_at(4) == NULL);
    CHECK(core_settings_at(-1) == NULL);

    /* Duplicates and incomplete descriptors are refused. */
    CHECK(core_settings_add(&bool_row) == 0);
    CHECK(core_settings_add(NULL) == 0);
    {
        CoreSetting broken = bool_row;
        broken.key = NULL;
        CHECK(core_settings_add(&broken) == 0);
    }
    CHECK(core_settings_count() == 4);

    /* Lookup and dispatch. */
    int v = -1;
    g_bool = 1;
    CHECK(core_settings_get("playback.persist", &v) == 1);
    CHECK(v == 1);
    CHECK(core_settings_get("no.such.key", &v) == 0);
    CHECK(core_settings_get("test.write_only", &v) == -1);

    CHECK(core_settings_set("playback.persist", 0) == 1);
    CHECK(g_bool == 0);

    /* Validation runs before the setter: an illegal value never reaches it. */
    g_int = 5;
    CHECK(core_settings_set("sound.volume_step", 0) == 0);
    CHECK(g_int == 5);
    CHECK(core_settings_set("sound.volume_step", 11) == 0);
    CHECK(g_int == 5);
    CHECK(core_settings_set("sound.volume_step", 10) == 1);
    CHECK(g_int == 10);

    /* ENUM_INT: range alone is not enough, the value must be in values[]. */
    CHECK(core_settings_value_valid(&enum_row, 0) == 1);
    CHECK(core_settings_value_valid(&enum_row, -14) == 1);
    CHECK(core_settings_value_valid(&enum_row, -10) == 0);
    CHECK(core_settings_value_valid(&enum_row, 5) == 0);
    CHECK(core_settings_value_valid(&enum_row, -17) == 0);
    g_enum = -14;
    CHECK(core_settings_set("sound.loudness_target.player", -10) == 0);
    CHECK(g_enum == -14);
    CHECK(core_settings_set("sound.loudness_target.player", -12) == 1);
    CHECK(g_enum == -12);

    /* BOOL rejects everything but 0/1. */
    CHECK(core_settings_value_valid(&bool_row, 2) == 0);
    CHECK(core_settings_value_valid(&bool_row, -1) == 0);

    /* Setter failure codes propagate unchanged (0 rejected, -1 failed). */
    g_bool = 0;
    g_set_rejects = 1;
    CHECK(core_settings_set("playback.persist", 1) == 0);
    CHECK(g_bool == 0);
    g_set_rejects = 0;
    g_set_fails = 1;
    CHECK(core_settings_set("playback.persist", 1) == -1);
    CHECK(g_bool == 0);
    g_set_fails = 0;

    /* Unknown key: get and set both refuse without touching anything. */
    CHECK(core_settings_set("no.such.key", 1) == 0);

    if (failures) {
        printf("settings_registry_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("settings_registry_test: OK (4 rows)\n");
    return 0;
}
