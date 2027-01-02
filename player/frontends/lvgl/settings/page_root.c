/* settings/page_root.c - the first Settings page.
 *
 * Three groups without labels: how it sounds and looks, what it is connected
 * to and runs on, and the device itself.  The values say what is on right now,
 * so a look at this page often saves opening another one.  They come from the
 * frontend's own copy of the daemon state; nothing here asks the daemon.
 * The names stay whole: a long value shortens and scrolls (ui_ticker.h).
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/ui/ui_effects.h"
#include "frontends/lvgl/ui/ui_ticker.h"
#include "musicos_frontend/mf_view.h"

#include <stdio.h>
#include <string.h>

/* ", " between the parts; a part that does not fit is left out. */
static void append(char *buf, size_t cap, const char *part) {
    size_t n = strlen(buf), need = strlen(part) + (n ? 2 : 0);
    if (!part[0] || n + need >= cap) return;
    snprintf(buf + n, cap - n, "%s%s", n ? ", " : "", part);
}

static void sound_text(const SettingsUI *s, char *buf, size_t cap) {
    buf[0] = '\0';
    if (!s->hooks.mf) return;
    ui_effects_names(buf, cap);
    const MfView *v = mf_view(s->hooks.mf);
    if (v && ui_eq_shapes(&v->eq)) append(buf, cap, TR(STR_EQ_TITLE));
}

static void connections_text(const SettingsUI *s, char *buf, size_t cap) {
    buf[0] = '\0';
    if (s->bt.powered) append(buf, cap, TR(STR_SET_PAGE_BLUETOOTH));
    if (s->wifi.powered) append(buf, cap, TR(STR_SET_PAGE_WIFI));
}

/* Free space of both volumes together; returns the used part, 0..1000. */
static int storage_text(const SettingsStatus *st, char *buf, size_t cap) {
    unsigned long long total = st->internal_total, used = st->internal_used;
    if (st->sd_mounted) {
        total += st->sd_total;
        used += st->sd_used;
    }
    if (used > total) used = total;
    buf[0] = '\0';
    if (st->scanning)
        snprintf(buf, cap, "%s", TR(STR_SET_STOR_BG_SCANNING));
    else if (total)
        snprintf(buf, cap, TR(STR_SET_ROOT_FREE_FMT),
                 (int)((total - used) / 1000000000ULL));
    return total ? (int)(used * 1000.0 / total) : 0;
}

static SettingsRow nav(SettingsUI *s, int *y, const char *icon, UiStrId title,
                       const char *value, int meter, SettingsPage page) {
    UiRowParams p = { .icon = icon, .title = TR(title), .value = value,
                      .ticker = 1, .chevron = 1, .meter = meter, .cb = nav_row_cb, .user = s };
    SettingsRow r = ui_row(s->host, *y, s->fonts, &p);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)page);
    *y += r.h;
    return r;
}

void build_root(SettingsUI *s) {
    SettingsRootRefs *g = &s->pg.root;
    int y = 0;
    g->sound = nav(s, &y, UI_ICON_EQUALIZER, STR_SET_PAGE_SOUND, "", 0, PAGE_SOUND);
    (void)nav(s, &y, LV_SYMBOL_PLAY, STR_SET_PAGE_PLAYBACK, NULL, 0, PAGE_PLAYBACK);
    (void)nav(s, &y, UI_ICON_BRIGHTNESS, STR_SET_PAGE_DISPLAY, NULL, 0, PAGE_DISPLAY);

    y += UI_GROUP_GAP;
    g->connections = nav(s, &y, LV_SYMBOL_WIFI, STR_SET_PAGE_CONNECTIVITY, "", 0,
                         PAGE_CONNECTIVITY);
    g->storage = nav(s, &y, LV_SYMBOL_SD_CARD, STR_SET_PAGE_STORAGE, "", 1,
                     PAGE_STORAGE);
    (void)nav(s, &y, LV_SYMBOL_POWER, STR_SET_PAGE_POWER, NULL, 0, PAGE_POWER);

    y += UI_GROUP_GAP;
    g->region = nav(s, &y, UI_ICON_CLOCK, STR_SET_PAGE_REGION, "", 0, PAGE_REGION);
    (void)nav(s, &y, UI_ICON_INFO, STR_SET_PAGE_ABOUT, NULL, 0, PAGE_ABOUT);

    /* As on the Sound page: ask once when the effects were never loaded. */
    if (s->hooks.mf && !mf_dsp_view(s->hooks.mf))
        (void)mf_dsp_refresh(s->hooks.mf);
}

void refresh_root(SettingsUI *s) {
    SettingsRootRefs *g = &s->pg.root;
    if (!g->storage.row) return;
    char buf[128];
    sound_text(s, buf, sizeof(buf));
    ui_ticker_set_text(g->sound.value, buf);
    connections_text(s, buf, sizeof(buf));
    ui_ticker_set_text(g->connections.value, buf);
    int used = storage_text(&s->status, buf, sizeof(buf));
    ui_ticker_set_text(g->storage.value, buf);
    if (lv_bar_get_value(g->storage.bar) != used)
        lv_bar_set_value(g->storage.bar, used, LV_ANIM_OFF);
    statusbar_clock_text(buf, sizeof(buf));
    ui_ticker_set_text(g->region.value, buf);
    ui_ticker_tick(g->sound.value, s->still);
    ui_ticker_tick(g->connections.value, s->still);
}
