/* core/settings.h - the declarative settings registry (ADR-0098 Phase 1).
 *
 * The settings *pages* (settings/) are an LVGL implementation detail; a
 * second frontend (iPod Classic, Win2k, a web remote) must be able to render
 * a settings screen without knowing any of it.  This registry is that
 * interface: every plain property declares its group, key, type, range and
 * the getter/setter pair that reads/writes the existing config files.
 *
 * The registry itself owns no state; it is a table of descriptors whose
 * callbacks point at the same setters the native pages use, so both paths
 * cannot drift.  Phase 2 serializes it as `settings.schema` / `settings.get` /
 * `settings.set`; today the app layer registers it at boot and the native
 * pages call through `core_settings_get/set`.
 *
 * Scope: single-scalar settings only.  Structured configs (PowerConfig,
 * DisplayConfig, EQ profiles) stay typed methods, not registry rows.
 */
#ifndef PLAYER_CORE_SETTINGS_H
#define PLAYER_CORE_SETTINGS_H

#include "daemon/core/player.h"

/* A row's type decides how a generic frontend renders and validates it. */
typedef enum {
    SETTINGS_BOOL = 0,     /* switch; value is 0/1 */
    SETTINGS_INT,          /* integer in [min, max] */
    SETTINGS_ENUM_INT,     /* one of `values[]` (labels optional) */
} SettingsType;

/* 1 on success, 0 when the value is rejected, -1 when the write failed. */
typedef int (*SettingsGet)(void *ctx);
typedef int (*SettingsSet)(void *ctx, int value);

typedef struct {
    const char *group;          /* human group name, e.g. "声音" */
    const char *key;            /* stable machine key, e.g. "sound.high_gain" */
    const char *title;          /* row title for a generic UI */
    SettingsType type;
    int min, max;               /* BOOL: 0/1; INT/ENUM_INT: allowed range */
    const int *values;          /* ENUM_INT only, `nvalues` entries */
    const char *const *labels;  /* ENUM_INT only, `nvalues` labels or NULL */
    int nvalues;
    SettingsGet get;
    SettingsSet set;
    void *ctx;
} CoreSetting;

/* Replace the table with `props` (a static array; copied by pointer).  The
 * registry only stores the descriptors, not the callbacks' context. */
void core_settings_reset(void);

/* Append one row.  Returns 1 on success, 0 when the table is full or the key
 * is already registered. */
int core_settings_add(const CoreSetting *prop);

/* Number of rows / row by index / row by key (NULL when unknown). */
int core_settings_count(void);
const CoreSetting *core_settings_at(int index);
const CoreSetting *core_settings_find(const char *key);

/* Read a row through its getter.  Returns 1 on success, 0 when the key is
 * unknown, -1 when the getter is missing. */
int core_settings_get(const char *key, int *out);

/* Validate against the row's type/range and write through its setter.  Returns
 * 1 on success, 0 when the key is unknown or the value is out of range, -1 when
 * the setter failed. */
int core_settings_set(const char *key, int value);

/* 1 when `value` is legal for `prop` (BOOL 0/1, INT min..max, ENUM in
 * values[]). */
int core_settings_value_valid(const CoreSetting *prop, int value);

/* Register the device's plain properties against `core`.  Called once at
 * startup; the entries are backed by the same audio/session/storage setters
 * the native settings pages use. */
void core_settings_register_defaults(PlayerCore *core);

#endif /* PLAYER_CORE_SETTINGS_H */
