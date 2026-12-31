/* app_peripherals.c - see app_peripherals.h. */
#include "frontends/lvgl/app/app_peripherals.h"

#include <stdio.h>
#include <string.h>

#include "musicos_frontend/mf.h"
#include "musicos_frontend/mf_commands.h"
#include "musicos_frontend/mf_media_io.h"
#include "musicos_frontend/mf_prefs.h"
#include "musicos_frontend/mf_view.h"
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/page/statusbar.h"
#include "shared/i18n.h"
#include "shared/region_config.h"

static const MfView *view_of(PlayerUI *ui) {
    return ui && ui->mf ? mf_view(ui->mf) : NULL;
}

void periph_bt_status(PlayerUI *ui, SettingsBtStatus *st) {
    const MfView *v = view_of(ui);
    memset(st, 0, sizeof(*st));
    if (!v) return;
    const MfBtView *b = &v->bt;

    /* "available" means the daemon-side backend has been started; state=="off"
     * is the all-zero snapshot before the radio is switched on. */
    st->available = b->present && strcmp(b->state, "off") != 0;
    st->initializing = !strcmp(b->state, "init");
    st->powered = b->powered;
    st->scanning = !strcmp(b->state, "scanning") || b->discovering;
    st->pairing = !strcmp(b->state, "pairing");
    st->connecting = !strcmp(b->state, "connecting");
    /* Transmitter UI only treats a real A2DP-source transport as connected; a
     * phone linked in reverse for Bluetooth Receiver lives in sink_connected. */
    st->connected = b->source_connected && b->source_addr[0];
    snprintf(st->current, sizeof(st->current), "%s",
             st->connected ? b->source_addr : "");
    st->sink_connected = b->sink_connected && b->sink_addr[0];
    snprintf(st->sink_addr, sizeof(st->sink_addr), "%s",
             st->sink_connected ? b->sink_addr : "");
    snprintf(st->codec, sizeof(st->codec), "%s", b->codec[0] ? b->codec : "SBC");
    snprintf(st->available_codecs, sizeof(st->available_codecs), "%s",
             b->available_codecs);
    snprintf(st->preferred_codec, sizeof(st->preferred_codec), "%s",
             b->preferred_codec[0] ? b->preferred_codec : "auto");
    snprintf(st->ldac_quality, sizeof(st->ldac_quality), "%s",
             b->ldac_quality[0] ? b->ldac_quality : "abr");
    st->auto_off_s = b->auto_off_s;
    st->sample_rate = b->sample_rate ? b->sample_rate : 44100;
    st->delay_ms = b->delay_ms;
    (void)i18n_localize(b->error, st->error, sizeof(st->error));

    for (int i = 0; i < b->device_count && i < SETTINGS_BT_MAX; i++) {
        SettingsBtDevice *d = &st->devices[st->device_count++];
        snprintf(d->address, sizeof(d->address), "%s", b->devices[i].address);
        snprintf(d->name, sizeof(d->name), "%s", b->devices[i].name);
        d->paired = b->devices[i].paired;
        d->connected = st->connected && !strcmp(d->address, st->current);
        d->a2dp_sink = b->devices[i].a2dp_sink ? 1 : 0;
        d->a2dp_source = b->devices[i].a2dp_source ? 1 : 0;
        d->rssi = b->devices[i].rssi;
        if (st->connected && !strcmp(d->address, st->current))
            snprintf(st->current_name, sizeof(st->current_name), "%s", d->name);
    }
    if (!st->current_name[0] && st->current[0])
        snprintf(st->current_name, sizeof(st->current_name), "%s", st->current);
}

int periph_bt_cmd(PlayerUI *ui, int kind, const char *address,
                  int seconds) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    MfError rc;
    switch (kind) {
    case 0: rc = mf_cmd_bt_power(ui->mf, true, &op); break;
    case 1: rc = mf_cmd_bt_power(ui->mf, false, &op); break;
    case 2: rc = mf_cmd_bt_scan(ui->mf, seconds, &op); break;
    case 3: rc = mf_cmd_bt_pair(ui->mf, address ? address : "", &op); break;
    case 4: rc = mf_cmd_bt_connect(ui->mf, address ? address : "", &op); break;
    case 5: rc = mf_cmd_bt_disconnect(ui->mf, &op); break;
    case 6: rc = mf_cmd_bt_forget(ui->mf, address ? address : "", &op); break;
    case 7: rc = mf_cmd_bt_set_auto_off(ui->mf, seconds, &op); break;
    default: return -1;
    }
    return rc == MF_OK ? 1 : -1;
}

int periph_bt_set_codec(PlayerUI *ui, const char *codec,
                        const char *ldac_quality) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    return mf_cmd_bt_set_codec(ui->mf, codec, ldac_quality, &op) == MF_OK
               ? 1 : -1;
}

void periph_wifi_status(PlayerUI *ui, SettingsWifiStatus *st) {
    const MfView *v = view_of(ui);
    memset(st, 0, sizeof(*st));
    if (!v) return;
    const MfWifiView *w = &v->wifi;
    st->available = w->present && w->available;
    snprintf(st->state, sizeof(st->state), "%s", w->state[0] ? w->state : "off");
    st->powered = w->powered ? 1 : 0;
    st->scanning = w->scanning ? 1 : 0;
    st->connected = w->connected ? 1 : 0;
    st->keep_awake = w->keep_awake ? 1 : 0;
    st->ssh_enabled = w->ssh_enabled ? 1 : 0;
    st->ssh_running = w->ssh_running ? 1 : 0;
    st->ssh_has_keys = w->ssh_has_keys ? 1 : 0;
    snprintf(st->ssid, sizeof(st->ssid), "%s", w->ssid);
    snprintf(st->ip, sizeof(st->ip), "%s", w->ip);
    snprintf(st->mac, sizeof(st->mac), "%s", w->mac);
    st->freq_mhz = w->freq_mhz;
    st->rssi = w->rssi;
    st->link_speed_mbps = w->link_speed_mbps;
    (void)i18n_localize(w->error, st->error, sizeof(st->error));
    for (int i = 0; i < w->network_count && i < SETTINGS_WIFI_MAX; i++) {
        SettingsWifiNetwork *d = &st->networks[st->network_count++];
        snprintf(d->ssid, sizeof(d->ssid), "%s", w->networks[i].ssid);
        d->rssi = w->networks[i].rssi;
        snprintf(d->security, sizeof(d->security), "%s", w->networks[i].security);
        d->supported = w->networks[i].supported ? 1 : 0;
        d->saved = w->networks[i].saved ? 1 : 0;
        d->connected = w->networks[i].connected ? 1 : 0;
    }
}

int periph_wifi_cmd(PlayerUI *ui, int kind, const char *ssid, const char *psk,
                    int flag) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    MfError rc;
    switch (kind) {
    case 0: rc = mf_cmd_wifi_power(ui->mf, flag != 0, &op); break;
    case 1: rc = mf_cmd_wifi_scan(ui->mf, &op); break;
    case 2: rc = mf_cmd_wifi_connect(ui->mf, ssid ? ssid : "", psk, &op); break;
    case 3: rc = mf_cmd_wifi_disconnect(ui->mf, &op); break;
    case 4: rc = mf_cmd_wifi_forget(ui->mf, ssid ? ssid : "", &op); break;
    case 5: rc = mf_cmd_wifi_set_keep_awake(ui->mf, flag != 0, &op); break;
    case 6: rc = mf_cmd_wifi_set_ssh(ui->mf, flag != 0, &op); break;
    default: return -1;
    }
    return rc == MF_OK ? 1 : -1;
}

void periph_airplay_status(PlayerUI *ui, SettingsAirplayStatus *st) {
    const MfView *v = view_of(ui);
    memset(st, 0, sizeof(*st));
    if (!v) return;
    const MfAirplayView *a = &v->airplay;
    st->available = a->present && a->available;
    snprintf(st->state, sizeof(st->state), "%s", a->state[0] ? a->state : "off");
    st->enabled = a->enabled ? 1 : 0;
    st->scanning = a->scanning ? 1 : 0;
    st->connecting = a->connecting ? 1 : 0;
    st->connected = a->connected ? 1 : 0;
    st->streaming = a->streaming ? 1 : 0;
    snprintf(st->current_id, sizeof(st->current_id), "%s", a->current_id);
    snprintf(st->current_name, sizeof(st->current_name), "%s", a->current_name);
    snprintf(st->current_ip, sizeof(st->current_ip), "%s", a->current_ip);
    st->current_port = a->current_port;
    snprintf(st->codec, sizeof(st->codec), "%s", a->codec[0] ? a->codec : "ALAC");
    st->sample_rate = a->sample_rate ? a->sample_rate : 44100;
    st->volume = a->volume;
    (void)i18n_localize(a->error, st->error, sizeof(st->error));
    for (int i = 0; i < a->device_count && i < SETTINGS_AIRPLAY_MAX; i++) {
        SettingsAirplayDevice *d = &st->devices[st->device_count++];
        snprintf(d->id, sizeof(d->id), "%s", a->devices[i].id);
        snprintf(d->name, sizeof(d->name), "%s", a->devices[i].name);
        snprintf(d->ip, sizeof(d->ip), "%s", a->devices[i].ip);
        d->port = a->devices[i].port;
        snprintf(d->model, sizeof(d->model), "%s", a->devices[i].model);
        d->acl = a->devices[i].acl;
        d->requires_pw = a->devices[i].requires_pw ? 1 : 0;
        d->is_airplay2 = a->devices[i].is_airplay2 ? 1 : 0;
        d->connected = a->devices[i].connected ? 1 : 0;
    }
}

int periph_airplay_cmd(PlayerUI *ui, int kind, const char *id, const char *pin,
                       int flag) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    MfError rc;
    switch (kind) {
    case 0: rc = mf_cmd_airplay_enable(ui->mf, flag != 0, &op); break;
    case 1: rc = mf_cmd_airplay_scan(ui->mf, &op); break;
    case 2: rc = mf_cmd_airplay_connect(ui->mf, id ? id : "", pin, &op); break;
    case 3: rc = mf_cmd_airplay_disconnect(ui->mf, &op); break;
    default: return -1;
    }
    return rc == MF_OK ? 1 : -1;
}

void periph_web_status(PlayerUI *ui, SettingsWebStatus *st) {
    const MfView *v = view_of(ui);
    memset(st, 0, sizeof(*st));
    snprintf(st->mode, sizeof(st->mode), "off");
    st->high_security = 1;
    st->port = 8080;
    if (!v || !v->web.present) return;
    const MfWebView *w = &v->web;
    st->available = w->available ? 1 : 0;
    snprintf(st->mode, sizeof(st->mode), "%s", w->mode[0] ? w->mode : "off");
    st->running = w->running ? 1 : 0;
    st->high_security = w->high_security ? 1 : 0;
    st->port = w->port > 0 ? w->port : 8080;
    snprintf(st->lan_ip, sizeof(st->lan_ip), "%s", w->lan_ip);
    snprintf(st->hostname, sizeof(st->hostname), "%s", w->hostname);
    snprintf(st->url, sizeof(st->url), "%s", w->url);
    snprintf(st->mdns_url, sizeof(st->mdns_url), "%s", w->mdns_url);
    st->pair_active = w->pair_active ? 1 : 0;
    snprintf(st->pair_code, sizeof(st->pair_code), "%s", w->pair_code);
    snprintf(st->pair_url, sizeof(st->pair_url), "%s", w->pair_url);
    st->pair_remaining_s = w->pair_remaining_s;
    st->lease_active = w->lease_active ? 1 : 0;
    st->lease_remaining_s = w->lease_remaining_s;
    st->quiescing = w->quiescing ? 1 : 0;
    (void)i18n_localize(w->error, st->error, sizeof(st->error));
}

int periph_web_cmd(PlayerUI *ui, int kind, const char *arg, int flag) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    MfError rc;
    switch (kind) {
    case 0: rc = mf_cmd_web_set_mode(ui->mf, arg ? arg : "off", &op); break;
    case 1: rc = mf_cmd_web_set_high_security(ui->mf, flag != 0, &op); break;
    case 2: rc = mf_cmd_web_pair_start(ui->mf, &op); break;
    case 3: rc = mf_cmd_web_pair_stop(ui->mf, &op); break;
    case 4: rc = mf_cmd_web_revoke_all(ui->mf, &op); break;
    default: return -1;
    }
    return rc == MF_OK ? 1 : -1;
}

void periph_region_status(PlayerUI *ui, SettingsRegionStatus *st) {
    const MfView *v = view_of(ui);
    memset(st, 0, sizeof(*st));
    snprintf(st->timezone, sizeof(st->timezone), "%s", "Asia/Shanghai");
    snprintf(st->locale, sizeof(st->locale), "%s",
             i18n_lang_code(i18n_lang()));
    st->clock_24h = 1;
    st->statusbar_clock = 1;
    st->ntp_auto = 1;
    if (!v || !v->region.present) return;
    if (v->region.timezone[0])
        snprintf(st->timezone, sizeof(st->timezone), "%s", v->region.timezone);
    if (!i18n_has_override() && v->region.locale[0])
        snprintf(st->locale, sizeof(st->locale), "%s", v->region.locale);
    st->clock_24h = v->region.clock_24h ? 1 : 0;
    st->statusbar_clock = v->region.statusbar_clock ? 1 : 0;
    st->ntp_auto = v->region.ntp_auto ? 1 : 0;
    st->ntp_syncing = v->region.ntp_syncing ? 1 : 0;
    st->ntp_last_ok = v->region.ntp_last_ok;
    (void)i18n_localize(v->region.ntp_error, st->ntp_error, sizeof(st->ntp_error));
}

int periph_region_set(PlayerUI *ui, const char *timezone, int clock_24h,
                      int ntp_auto) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    MfError rc = mf_cmd_region_set(ui->mf, timezone, clock_24h, ntp_auto, &op);
    if (rc != MF_OK) return -1;
    /* Apply optimistically so the status bar and page clock update right away. */
    const MfView *v = view_of(ui);
    RegionConfig cfg;
    region_config_defaults(&cfg);
    if (v && v->region.timezone[0])
        snprintf(cfg.timezone, sizeof(cfg.timezone), "%s", v->region.timezone);
    if (timezone && timezone[0])
        snprintf(cfg.timezone, sizeof(cfg.timezone), "%s", timezone);
    cfg.clock_24h = clock_24h >= 0 ? (clock_24h ? 1 : 0)
                                   : (v && v->region.present ? (v->region.clock_24h ? 1 : 0) : 1);
    cfg.statusbar_clock = v && v->region.present ? (v->region.statusbar_clock ? 1 : 0) : 1;
    cfg.ntp_auto = ntp_auto >= 0 ? (ntp_auto ? 1 : 0)
                                 : (v && v->region.present ? (v->region.ntp_auto ? 1 : 0) : 1);
    region_config_clamp(&cfg);
    region_config_set_active(&cfg);
    region_config_apply_tz(cfg.timezone);
    if (ui->statusbar) statusbar_tick(ui->statusbar);
    player_ui_statusbar_dirty();
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    return 1;
}

int periph_region_set_statusbar_clock(PlayerUI *ui, int on) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    if (mf_cmd_region_set_statusbar_clock(ui->mf, on != 0, &op) != MF_OK)
        return -1;
    const MfView *v = view_of(ui);
    RegionConfig cfg;
    region_config_defaults(&cfg);
    if (v && v->region.timezone[0])
        snprintf(cfg.timezone, sizeof(cfg.timezone), "%s", v->region.timezone);
    cfg.clock_24h = v && v->region.present ? (v->region.clock_24h ? 1 : 0) : 1;
    cfg.statusbar_clock = on ? 1 : 0;
    cfg.ntp_auto = v && v->region.present ? (v->region.ntp_auto ? 1 : 0) : 1;
    region_config_clamp(&cfg);
    region_config_set_active(&cfg);
    if (ui->statusbar) statusbar_tick(ui->statusbar);
    player_ui_statusbar_dirty();
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    return 1;
}

int periph_region_set_locale(PlayerUI *ui, const char *locale) {
    if (!ui || !ui->mf || !locale || !locale[0]) return -1;
    I18nLang want = I18N_LANG_ZH_CN;
    if (i18n_parse_lang(locale, &want) != 0) return -1;
    const char *code = i18n_lang_code(want);
    MfOpId op = 0;
    if (mf_cmd_region_set_locale(ui->mf, code, &op) != MF_OK) return -1;
    int changed = (i18n_lang() != want);
    i18n_set_lang(want);
    return changed ? 1 : 0;
}

int periph_region_set_time(PlayerUI *ui, long long epoch_s) {
    if (!ui || !ui->mf) return -1;
#ifdef MUSICOS_HOST
    (void)epoch_s;
    return -1;
#else
    MfOpId op = 0;
    return mf_cmd_region_set_time(ui->mf, (int64_t)epoch_s, &op) == MF_OK
               ? 1 : -1;
#endif
}

int periph_region_ntp_sync(PlayerUI *ui) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    return mf_cmd_region_ntp_sync(ui->mf, &op) == MF_OK ? 1 : -1;
}

#define SHELL_PREFS_NS "shell"

void periph_shell_prefs_register(PlayerUI *ui) {
    if (!ui || !ui->mf) return;
    MfPrefItemDesc items[3];
    memset(items, 0, sizeof(items));
    items[0].key = "lockscreen";
    items[0].title = "Lock Screen on Wake";
    items[0].group = "Display";
    items[0].type = MF_PREF_BOOL;
    items[0].def_bool = true;
    items[1].key = "battery_pct";
    items[1].title = "Show Battery Percentage";
    items[1].group = "Power";
    items[1].type = MF_PREF_BOOL;
    items[1].def_bool = true;
    HomeTiles tiles;
    char tiles_def[HOME_TILES_TEXT];
    home_tiles_default(&tiles);
    home_tiles_format(&tiles, tiles_def, sizeof(tiles_def));
    items[2].key = "home_tiles";
    items[2].title = "Main Menu Tiles (- hides)";
    items[2].group = "Display";
    items[2].type = MF_PREF_STRING;
    items[2].def_str = tiles_def;
    MfOpId op = 0;
    (void)mf_cmd_frontend_settings_register(ui->mf, SHELL_PREFS_NS,
                                            "musicOS Shell", items, 3, &op);
}

void periph_shell_prefs_sync(PlayerUI *ui) {
    if (!ui || !ui->mf) return;
    const MfPrefSnapshot *snap = mf_frontend_prefs_view(ui->mf);
    if (!snap || strcmp(snap->ns, SHELL_PREFS_NS) != 0) return;
    ui->lockscreen_enabled = mf_pref_get_bool(snap, "lockscreen", true) ? 1 : 0;
    ui->battery_pct_visible = mf_pref_get_bool(snap, "battery_pct", true) ? 1 : 0;
    statusbar_set_battery_pct_visible(ui->statusbar, ui->battery_pct_visible);
    home_tiles_parse(&ui->home_tiles, mf_pref_get_str(snap, "home_tiles", ""));
    quick_menu_set_layout(ui->quick, &ui->home_tiles);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    player_ui_statusbar_dirty();
}

void periph_home_tiles_get(void *ctx, HomeTiles *out) {
    *out = ((PlayerUI *)ctx)->home_tiles;
}

int periph_home_tiles_set(void *ctx, const HomeTiles *tiles) {
    PlayerUI *ui = (PlayerUI *)ctx;
    ui->home_tiles = *tiles;
    quick_menu_set_layout(ui->quick, tiles);
    if (!ui->mf) return -1;
    MfPrefEntry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.key, sizeof(e.key), "home_tiles");
    e.val.type = MF_PREF_STRING;
    home_tiles_format(tiles, e.val.sval, sizeof(e.val.sval));
    MfOpId op = 0;
    return mf_cmd_frontend_prefs_set(ui->mf, SHELL_PREFS_NS, &e, 1, &op) == MF_OK
               ? 0 : -1;
}

static int shell_pref_set_bool(PlayerUI *ui, const char *key, int on) {
    if (!ui || !ui->mf || !key) return -1;
    MfPrefEntry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.key, sizeof(e.key), "%s", key);
    e.val.type = MF_PREF_BOOL;
    e.val.bval = on != 0;
    MfOpId op = 0;
    return mf_cmd_frontend_prefs_set(ui->mf, SHELL_PREFS_NS, &e, 1, &op) == MF_OK
               ? 1 : -1;
}

int periph_lockscreen_get(PlayerUI *ui) {
    return ui ? (ui->lockscreen_enabled ? 1 : 0) : 1;
}

int periph_lockscreen_set(PlayerUI *ui, int on) {
    int want = on ? 1 : 0;
    if (shell_pref_set_bool(ui, "lockscreen", want) < 0) return -1;
    ui->lockscreen_enabled = want;
    return 1;
}

int periph_battery_pct_get(PlayerUI *ui) {
    return ui ? (ui->battery_pct_visible ? 1 : 0) : 1;
}

int periph_battery_pct_set(PlayerUI *ui, int on) {
    int want = on ? 1 : 0;
    if (shell_pref_set_bool(ui, "battery_pct", want) < 0) return -1;
    ui->battery_pct_visible = want;
    statusbar_set_battery_pct_visible(ui->statusbar, want);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    player_ui_statusbar_dirty();
    return 1;
}

static UsbDacState usbdac_state_of(const char *s) {
    if (!strcmp(s, "connecting")) return USB_DAC_CONNECTING;
    if (!strcmp(s, "ready")) return USB_DAC_READY;
    if (!strcmp(s, "streaming")) return USB_DAC_STREAMING;
    if (!strcmp(s, "disconnected")) return USB_DAC_DISCONNECTED;
    if (!strcmp(s, "error")) return USB_DAC_ERROR;
    return USB_DAC_OFF;
}

void periph_usbdac_status(PlayerUI *ui, UsbDacStatus *out) {
    const MfView *v = view_of(ui);
    memset(out, 0, sizeof(*out));
    if (!v) return;
    const MfUsbDacView *d = &v->usbdac;
    out->state = usbdac_state_of(d->state);
    (void)i18n_localize(d->host, out->host, sizeof(out->host));
    out->usb_speed = d->usb_speed;
    out->uptime_s = d->uptime_s;
    out->charging = d->charging ? 1 : 0;
    out->rate = d->rate;
    out->bits = d->bits;
    out->channels = d->channels;
    snprintf(out->format, sizeof(out->format), "%s", d->format);
    out->latency_ms = d->latency_ms;
    out->buffer_ms = d->buffer_ms;
    out->xrun = d->xrun;
    out->data_mb = d->data_mb;
    out->level = d->level;
    (void)i18n_localize(d->error, out->error, sizeof(out->error));
    (void)i18n_localize(d->host_detail, out->host_detail, sizeof(out->host_detail));
    (void)i18n_localize(d->alt, out->alt, sizeof(out->alt));
    snprintf(out->endpoint, sizeof(out->endpoint), "%s", d->endpoint);
}

/* The SDK's external-input scope returns interleaved int16 stereo frames; the
 * mode pages keep the older int32/rate/channels shape. */
static int scope_read(PlayerUI *ui, MfScopeSource source, int32_t *dst,
                      int max_frames, int *rate, int *channels) {
    if (!ui || !ui->mf || !dst || max_frames <= 0) return -1;
    enum { MAX_FRAMES = 2048 };
    int16_t tmp[MAX_FRAMES * 2];
    int frames = max_frames < MAX_FRAMES ? max_frames : MAX_FRAMES;
    int n = mf_scope_read_stereo(ui->mf, source, tmp, frames);
    if (n <= 0) return n;
    /* The SDK scope returns signed 16-bit samples, while ScopeView draws an
     * int32 PCM scale (+/-2^31).  Sign-extend into the upper half so the
     * waveform keeps its real amplitude instead of collapsing to a flat line. */
    for (int i = 0; i < n * 2; i++) dst[i] = (int32_t)tmp[i] << 16;
    const MfView *v = view_of(ui);
    if (rate)
        *rate = source == MF_SCOPE_BT_SINK ? (v ? v->btsink.sample_rate : 0)
                                           : (v ? v->usbdac.rate : 0);
    if (channels)
        *channels = source == MF_SCOPE_BT_SINK
                        ? (v && v->btsink.channels ? v->btsink.channels : 2)
                        : (v && v->usbdac.channels ? v->usbdac.channels : 2);
    return n;
}

int periph_usbdac_scope(PlayerUI *ui, int32_t *dst, int max_frames,
                        int *rate, int *channels) {
    return scope_read(ui, MF_SCOPE_USBDAC, dst, max_frames, rate, channels);
}

int periph_usbdac_set_buffer(PlayerUI *ui, int ms) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    /* Callers display the selected value and expect ms (not a boolean); the
     * 2 s usbdac.get refresh later confirms the backend's actual buffer. */
    return mf_cmd_usbdac_set_buffer(ui->mf, ms, &op) == MF_OK ? ms : -1;
}

int periph_usbdac_set_power(PlayerUI *ui, int on) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    return mf_cmd_usbdac_set(ui->mf, on ? true : false, &op) == MF_OK ? 1 : -1;
}

static BtSinkState btsink_state_of(const char *s) {
    if (!strcmp(s, "waiting")) return BT_SINK_WAITING;
    if (!strcmp(s, "connecting")) return BT_SINK_CONNECTING;
    if (!strcmp(s, "streaming")) return BT_SINK_STREAMING;
    if (!strcmp(s, "disconnected")) return BT_SINK_DISCONNECTED;
    if (!strcmp(s, "error")) return BT_SINK_ERROR;
    return BT_SINK_IDLE;
}

void periph_btsink_status(PlayerUI *ui, BtSinkStatus *out) {
    const MfView *v = view_of(ui);
    memset(out, 0, sizeof(*out));
    if (!v) return;
    const MfBtSinkView *b = &v->btsink;
    out->state = btsink_state_of(b->state);
    (void)i18n_localize(b->device, out->device, sizeof(out->device));
    snprintf(out->address, sizeof(out->address), "%s", b->address);
    snprintf(out->codec, sizeof(out->codec), "%s", b->codec);
    snprintf(out->title, sizeof(out->title), "%s", b->title);
    snprintf(out->artist, sizeof(out->artist), "%s", b->artist);
    snprintf(out->album, sizeof(out->album), "%s", b->album);
    snprintf(out->play_status, sizeof(out->play_status), "%s", b->play_status);
    out->position_ms = b->position_ms;
    out->duration_ms = b->duration_ms;
    out->sample_rate = b->sample_rate;
    out->channels = b->channels;
    out->buffer_ms = b->buffer_ms;
    out->delay_ms = b->delay_ms;
    out->dropped = b->dropped;
    out->xrun = b->xrun;
    out->uptime_s = b->uptime_s;
    out->data_mb = b->data_mb;
    out->level = b->level;
    out->playing = b->playing ? 1 : 0;
    (void)i18n_localize(b->error, out->error, sizeof(out->error));
    snprintf(out->adapter_name, sizeof(out->adapter_name), "%s",
             b->adapter_name);
    out->discoverable = b->discoverable ? 1 : 0;
    out->transport_ready = b->transport_ready ? 1 : 0;
    out->endpoint_ready = b->endpoint_ready ? 1 : 0;
    out->bluealsa_present = b->bluealsa_present ? 1 : 0;
    for (int i = 0; i < b->peer_count && i < BT_SINK_MAX_PEERS; i++) {
        BtSinkPeer *p = &out->peers[out->peer_count++];
        snprintf(p->name, sizeof(p->name), "%s", b->peers[i].name);
        snprintf(p->address, sizeof(p->address), "%s", b->peers[i].address);
        p->connected = b->peers[i].connected ? 1 : 0;
    }
}

int periph_btsink_scope(PlayerUI *ui, int32_t *dst, int max_frames,
                        int *rate, int *channels) {
    return scope_read(ui, MF_SCOPE_BT_SINK, dst, max_frames, rate, channels);
}

int periph_btsink_forget(PlayerUI *ui, const char *address) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    return mf_cmd_btsink_forget(ui->mf, address ? address : "", &op) == MF_OK
               ? 1 : -1;
}

int periph_btsink_set_power(PlayerUI *ui, int on) {
    if (!ui || !ui->mf) return -1;
    MfOpId op = 0;
    return mf_cmd_btsink_set(ui->mf, on ? true : false, &op) == MF_OK ? 1 : -1;
}
