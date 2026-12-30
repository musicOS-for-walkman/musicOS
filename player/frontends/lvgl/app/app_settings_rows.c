/* app_settings_rows.c - the service's settings rows by key, and the Sound
 * Effects page hooks built on them (settings/page_sound_fx.c). */
#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "musicos_frontend/mf.h"
#include "musicos_frontend/mf_commands.h"

#include <string.h>

/* Settings read/write go through the committed schema in every frontend
 * build; the split shell's daemon owns the rows (ADR-0100 Phase 3e). */
int settings_read(PlayerUI *ui, const char *key, int *out) {
    const MfSettingsSchema *schema = ui && ui->mf ? mf_settings_schema(ui->mf) : NULL;
    if (schema) {
        for (int i = 0; i < schema->count; i++)
            if (!strcmp(schema->items[i].key, key)) {
                *out = schema->items[i].value;
                return 1;
            }
    }
    return 0;
}

int settings_write(PlayerUI *ui, const char *key, int value) {
    if (ui && ui->mf) {
        MfOpId op = 0;
        return mf_cmd_settings_set(ui->mf, key, value, &op) == MF_OK ? 1 : 0;
    }
    return 0;
}

int settings_get_fx_cb(void *ctx, const char *key) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, key, &v) == 1 ? v : 0;
}

/* 0 = sent, -1 = the service cannot take it. */
int settings_set_fx_cb(void *ctx, const char *key, int value) {
    return settings_write((PlayerUI *)ctx, key, value) == 1 ? 0 : -1;
}
