/* core/settings.c - the settings registry mechanism (see core/settings.h).
 *
 * A fixed table of descriptors: the device has a few dozen scalar settings,
 * so dynamic allocation would only add failure paths.  Registration is
 * process-global because every frontend in the process sees the same device.
 */
#include "daemon/core/settings.h"

#include <string.h>

#define CORE_SETTINGS_MAX 48

static const CoreSetting *g_props[CORE_SETTINGS_MAX];
static int g_count;

void core_settings_reset(void) {
    memset(g_props, 0, sizeof(g_props));
    g_count = 0;
}

int core_settings_add(const CoreSetting *prop) {
    if (!prop || !prop->key || !prop->group) return 0;
    if (g_count >= CORE_SETTINGS_MAX) return 0;
    if (core_settings_find(prop->key)) return 0;
    g_props[g_count++] = prop;
    return 1;
}

int core_settings_count(void) {
    return g_count;
}

const CoreSetting *core_settings_at(int index) {
    if (index < 0 || index >= g_count) return NULL;
    return g_props[index];
}

const CoreSetting *core_settings_find(const char *key) {
    if (!key) return NULL;
    for (int i = 0; i < g_count; i++)
        if (!strcmp(g_props[i]->key, key)) return g_props[i];
    return NULL;
}

int core_settings_value_valid(const CoreSetting *prop, int value) {
    if (!prop) return 0;
    switch (prop->type) {
    case SETTINGS_BOOL:
        return value == 0 || value == 1;
    case SETTINGS_INT:
        return value >= prop->min && value <= prop->max;
    case SETTINGS_ENUM_INT:
        if (value < prop->min || value > prop->max) return 0;
        if (!prop->values || prop->nvalues <= 0) return 1;
        for (int i = 0; i < prop->nvalues; i++)
            if (prop->values[i] == value) return 1;
        return 0;
    }
    return 0;
}

int core_settings_get(const char *key, int *out) {
    const CoreSetting *prop = core_settings_find(key);
    if (!prop) return 0;
    if (!prop->get) return -1;
    int v = prop->get(prop->ctx);
    if (out) *out = v;
    return 1;
}

int core_settings_set(const char *key, int value) {
    const CoreSetting *prop = core_settings_find(key);
    if (!prop) return 0;
    if (!core_settings_value_valid(prop, value)) return 0;
    if (!prop->set) return -1;
    return prop->set(prop->ctx, value);
}
