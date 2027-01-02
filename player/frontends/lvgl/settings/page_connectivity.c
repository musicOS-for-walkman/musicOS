/* settings/page_connectivity.c - Connectivity hub page (Wi-Fi, Bluetooth, USB). */
#include "frontends/lvgl/settings/internal.h"

#include <string.h>

static void format_wifi_summary(const SettingsWifiStatus *w,
                                const char **sub_out, const char **val_out) {
    *sub_out = (w->connected && w->ssid[0])
                   ? w->ssid
                   : TR(w->powered ? STR_DISCONNECTED : STR_DISABLED);
    *val_out = w->connected ? TR(STR_CONNECTED)
                            : (w->powered ? TR(STR_ENABLED) : "");
}

static void format_bt_summary(const SettingsBtStatus *b,
                              const char **sub_out, const char **val_out) {
#ifdef MUSICOS_HOST
    if (!b->available && !b->powered) {
        *sub_out = NULL;
        *val_out = TR(STR_DEVICE_ONLY);
        return;
    }
#endif
    if (b->connected && b->current_name[0]) {
        *sub_out = b->current_name;
        *val_out = TR(STR_CONNECTED);
    } else if (b->powered) {
        *sub_out = TR(STR_DISCONNECTED);
        *val_out = TR(STR_ENABLED);
    } else {
        *sub_out = TR(STR_DISABLED);
        *val_out = "";
    }
}

void build_connectivity(SettingsUI *s) {
    int y = 0;

    const char *wsub = NULL, *wval = NULL;
    format_wifi_summary(&s->wifi, &wsub, &wval);
    SettingsRow r = add_row(s, &y, LV_SYMBOL_WIFI, TR(STR_SET_PAGE_WIFI),
                            wsub, wval, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_WIFI);
    s->pg.conn.wifi = r;

    const char *bsub = NULL, *bval = NULL;
    format_bt_summary(&s->bt, &bsub, &bval);
    r = add_row(s, &y, LV_SYMBOL_BLUETOOTH,
                TR(STR_SET_PAGE_BLUETOOTH), bsub, bval, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BLUETOOTH);
    s->pg.conn.bt = r;

    r = add_row(s, &y, LV_SYMBOL_USB, TR(STR_SET_PAGE_USB), NULL,
#ifdef MUSICOS_HOST
                TR(STR_PREVIEW_MODE),
#else
                NULL,
#endif
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_USB);
    s->pg.conn.usb = r;
}

void refresh_connectivity(SettingsUI *s) {
    if (!s || s->page != PAGE_CONNECTIVITY) return;
    if (s->pg.conn.wifi.row) {
        const char *wsub = NULL, *wval = NULL;
        format_wifi_summary(&s->wifi, &wsub, &wval);
        ui_label_set_if_changed(s->pg.conn.wifi.sub, wsub);
        ui_label_set_if_changed(s->pg.conn.wifi.value, wval);
    }
    if (s->pg.conn.bt.row) {
        const char *bsub = NULL, *bval = NULL;
        format_bt_summary(&s->bt, &bsub, &bval);
        if (s->pg.conn.bt.sub && bsub)
            ui_label_set_if_changed(s->pg.conn.bt.sub, bsub);
        if (s->pg.conn.bt.value && bval)
            ui_label_set_if_changed(s->pg.conn.bt.value, bval);
    }
}
