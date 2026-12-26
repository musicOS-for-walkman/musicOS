/* power_json.c - see power_json.h. */
#include "power_json.h"

#include <stddef.h>
#include <string.h>

/* Every field power_config_save() writes, declared once.  The offsetof form
 * keeps the key name and the struct member in sync (no hand-written getter
 * per field, which is where the frontend bridge used to drift). */
typedef struct {
    const char *key;
    size_t offset;
} PowerField;

static const PowerField k_fields[] = {
    { "dim_after_s", offsetof(PowerConfig, dim_after_s) },
    { "screen_off_after_s", offsetof(PowerConfig, screen_off_after_s) },
    { "screen_off_on_power_s", offsetof(PowerConfig, screen_off_on_power_s) },
    { "auto_shutdown_s", offsetof(PowerConfig, auto_shutdown_s) },
    { "playback_counts_as_activity",
      offsetof(PowerConfig, playback_counts_as_activity) },
    { "auto_suspend", offsetof(PowerConfig, auto_suspend) },
    { "long_press_ms", offsetof(PowerConfig, long_press_ms) },
    { "perf_mode", offsetof(PowerConfig, perf_mode) },
    { "backlight_pct", offsetof(PowerConfig, backlight_pct) },
    { "vis_high_fps", offsetof(PowerConfig, vis_high_fps) },
    { "vis_keep_awake", offsetof(PowerConfig, vis_keep_awake) },
    { "low_battery_warn_pct", offsetof(PowerConfig, low_battery_warn_pct) },
    { "low_battery_off_pct", offsetof(PowerConfig, low_battery_off_pct) },
    { "low_battery_off_mv", offsetof(PowerConfig, low_battery_off_mv) },
    { "low_battery_off_delay_s",
      offsetof(PowerConfig, low_battery_off_delay_s) },
};

static int *field_ptr(PowerConfig *cfg, const PowerField *f) {
    return (int *)(void *)((char *)cfg + f->offset);
}

void power_config_to_json(const PowerConfig *cfg, JsonWriter *w) {
    if (!cfg || !w) return;
    for (size_t i = 0; i < sizeof(k_fields) / sizeof(k_fields[0]); i++) {
        const PowerField *f = &k_fields[i];
        const int *v = (const int *)(const void *)((const char *)cfg + f->offset);
        json_int(w, f->key, *v);
    }
}

int power_config_apply_json(PowerConfig *cfg, const JsonVal *obj) {
    if (!cfg || !obj) return 0;
    int applied = 0;
    for (size_t i = 0; i < sizeof(k_fields) / sizeof(k_fields[0]); i++) {
        const PowerField *f = &k_fields[i];
        const JsonVal *v = json_get(obj, f->key);
        if (!v || v->type != JSON_NUM) continue;
        *field_ptr(cfg, f) = (int)v->num;
        applied++;
    }
    return applied;
}
