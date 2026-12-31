/* frontend/src/mf_commands_domains.c - peripheral, display, EQ and settings
 * commands (ADR-0100 Phase 1b).
 *
 * Split out of mf_commands.c for the A10 line ceiling.  All of these share the
 * same non-blocking envelope: commit point + op_id + the bounded send queue.
 */
#include "mf_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

MfError mf_cmd_storage_mount(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "storage.mount", NULL, op_out);
}

MfError mf_cmd_storage_unmount(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "storage.unmount", NULL, op_out);
}

MfError mf_cmd_storage_set_auto_mount(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "storage.set_auto_mount", extra, op_out);
}

MfError mf_cmd_storage_ums(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "storage.ums", extra, op_out);
}

MfError mf_opt_usage_refresh(MfClient *mf) {
    if (!mf) return MF_ERR_INVALID_ARG;
    return mf__enqueue_read_kind(mf, MF_REQ_OPT_USAGE, 0,
                                 "system.opt_usage", "{}");
}

MfError mf_cmd_opt_reset(MfClient *mf, uint32_t mask, bool reboot,
                         MfOpId *op_out) {
    if (!mf) return MF_ERR_INVALID_ARG;
    mask &= (MF_OPT_RESET_CACHE | MF_OPT_RESET_LIBRARY |
             MF_OPT_RESET_ADDONS | MF_OPT_RESET_SETTINGS);
    if (mask == 0) return MF_ERR_INVALID_ARG;
    char extra[128];
    snprintf(extra, sizeof(extra),
             "{\"cache\":%d,\"library\":%d,\"addons\":%d,"
             "\"settings\":%d,\"reboot\":%d}",
             (mask & MF_OPT_RESET_CACHE) ? 1 : 0,
             (mask & MF_OPT_RESET_LIBRARY) ? 1 : 0,
             (mask & MF_OPT_RESET_ADDONS) ? 1 : 0,
             (mask & MF_OPT_RESET_SETTINGS) ? 1 : 0,
             reboot ? 1 : 0);
    return mf__command(mf, "system.opt_reset", extra, op_out);
}

MfError mf_cmd_bt_power(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "bt.power", extra, op_out);
}

MfError mf_cmd_bt_scan(MfClient *mf, int seconds, MfOpId *op_out) {
    if (seconds < 0) seconds = 0;
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"seconds\":%d}", seconds);
    return mf__command(mf, "bt.scan", extra, op_out);
}

static MfError bt_address_command(MfClient *mf, const char *method,
                                  const char *address, MfOpId *op_out) {
    char extra[256];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "address", address);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, method, doc, op_out);
}

MfError mf_cmd_bt_pair(MfClient *mf, const char *address, MfOpId *op_out) {
    if (!address || !address[0]) return MF_ERR_INVALID_ARG;
    return bt_address_command(mf, "bt.pair", address, op_out);
}

MfError mf_cmd_bt_connect(MfClient *mf, const char *address, MfOpId *op_out) {
    if (!address || !address[0]) return MF_ERR_INVALID_ARG;
    return bt_address_command(mf, "bt.connect", address, op_out);
}

MfError mf_cmd_bt_disconnect(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "bt.connect", NULL, op_out);
}

MfError mf_cmd_bt_forget(MfClient *mf, const char *address, MfOpId *op_out) {
    char params[160];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "address", address ? address : "");
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "bt.forget", doc, op_out);
}

MfError mf_cmd_bt_set_auto_off(MfClient *mf, int seconds, MfOpId *op_out) {
    if (seconds < 0) return MF_ERR_INVALID_ARG;
    char extra[48];
    snprintf(extra, sizeof(extra), "{\"seconds\":%d}", seconds);
    MfError rc = mf__command(mf, "bt.set_auto_off", extra, op_out);
    if (rc == MF_OK) {
        mf->view.bt.auto_off_s = seconds;
        mf->view.dirty |= MF_DIRTY_BT;
    }
    return rc;
}

MfError mf_cmd_bt_set_codec(MfClient *mf, const char *codec,
                            const char *ldac_quality, MfOpId *op_out) {
    if ((!codec || !codec[0]) && (!ldac_quality || !ldac_quality[0]))
        return MF_ERR_INVALID_ARG;
    char params[160];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    if (codec && codec[0]) json_str(&w, "codec", codec);
    if (ldac_quality && ldac_quality[0])
        json_str(&w, "ldac_quality", ldac_quality);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    MfError rc = mf__command(mf, "bt.set_codec", doc, op_out);
    if (rc == MF_OK) {
        if (codec && codec[0])
            snprintf(mf->view.bt.preferred_codec,
                     sizeof(mf->view.bt.preferred_codec), "%s", codec);
        if (ldac_quality && ldac_quality[0])
            snprintf(mf->view.bt.ldac_quality,
                     sizeof(mf->view.bt.ldac_quality), "%s", ldac_quality);
        mf->view.dirty |= MF_DIRTY_BT;
    }
    return rc;
}

MfError mf_cmd_bt_addon_decide(MfClient *mf, const char *action, bool confirm,
                               MfOpId *op_out) {
    if (!action || (strcmp(action, "install") != 0 && strcmp(action, "remove") != 0))
        return MF_ERR_INVALID_ARG;
    char params[96];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "action", action);
    json_bool(&w, "confirm", confirm ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    MfError rc = mf__command(mf, "bt.addon_decide", doc, op_out);
    if (rc == MF_OK) {
        snprintf(mf->view.bt.addon_pending,
                 sizeof(mf->view.bt.addon_pending), "none");
        mf->view.bt.addon_file[0] = 0;
        mf->view.bt.addon_size = 0;
        if (confirm) mf->view.bt.addon_busy = true;
        mf->view.dirty |= MF_DIRTY_BT;
    }
    return rc;
}

MfError mf_cmd_btsink_set(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "btsink.set", extra, op_out);
}

MfError mf_cmd_btsink_forget(MfClient *mf, const char *address,
                             MfOpId *op_out) {
    char params[160];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "address", address ? address : "");
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "btsink.forget", doc, op_out);
}

MfError mf_cmd_usbdac_set(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "usbdac.set", extra, op_out);
}

MfError mf_cmd_usbdac_set_buffer(MfClient *mf, int buffer_ms, MfOpId *op_out) {
    if (buffer_ms < 1 || buffer_ms > 500) return MF_ERR_INVALID_ARG;
    char extra[40];
    snprintf(extra, sizeof(extra), "{\"ms\":%d}", buffer_ms);
    MfError rc = mf__command(mf, "usbdac.set_buffer", extra, op_out);
    /* Reflect the write immediately in the view's latency row; the 2 s
     * usbdac.get refresh confirms the backend's actual buffer. */
    if (rc == MF_OK) {
        mf->view.usbdac.buffer_ms = buffer_ms;
        mf->view.dirty |= MF_DIRTY_USBDAC;
    }
    return rc;
}

static const char *eq_type_name(MfEqBandType type) {
    switch (type) {
    case MF_EQ_TYPE_LOW_SHELF: return "low_shelf";
    case MF_EQ_TYPE_HIGH_SHELF: return "high_shelf";
    case MF_EQ_TYPE_NOTCH: return "notch";
    case MF_EQ_TYPE_ALL_PASS: return "all_pass";
    case MF_EQ_TYPE_PEAK:
    default: return "peak";
    }
}

MfError mf_cmd_eq_set_band(MfClient *mf, const MfEqBand *band, MfOpId *op_out) {
    if (!band || band->index < 0 || band->index >= MF_EQ_BANDS)
        return MF_ERR_INVALID_ARG;
    if (band->type < MF_EQ_TYPE_LOW_SHELF ||
        band->type > MF_EQ_TYPE_ALL_PASS)
        return MF_ERR_INVALID_ARG;
    if (!isfinite(band->fc) || !isfinite(band->q) || !isfinite(band->gain_db))
        return MF_ERR_INVALID_ARG;
    if (band->fc <= 0.0 || band->q <= 0.0 || band->gain_db < -60.0 ||
        band->gain_db > 60.0)
        return MF_ERR_INVALID_ARG;
    char extra[192];
    snprintf(extra, sizeof(extra),
             "{\"index\":%d,\"type\":\"%s\",\"fc\":%.6f,\"q\":%.6f,"
             "\"gain\":%.6f,\"on\":%d}",
             band->index, eq_type_name(band->type), band->fc, band->q,
             band->gain_db, band->on ? 1 : 0);
    return mf__command(mf, "eq.set_band", extra, op_out);
}

MfError mf_cmd_eq_set_preamp(MfClient *mf, bool auto_gain, double manual_db,
                             MfOpId *op_out) {
    if (!isfinite(manual_db) || manual_db < -60.0 || manual_db > 60.0)
        return MF_ERR_INVALID_ARG;
    char extra[96];
    snprintf(extra, sizeof(extra), "{\"preamp_auto\":%d,\"preamp_db\":%.6f}",
             auto_gain ? 1 : 0, manual_db);
    return mf__command(mf, "eq.set_preamp", extra, op_out);
}

MfError mf_cmd_eq_set_curve(MfClient *mf, const MfEqView *curve,
                            MfOpId *op_out) {
    if (!curve) return MF_ERR_INVALID_ARG;
    char extra[1024];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_arr_open(&w, "bands");
    for (int i = 0; i < curve->band_count && i < MF_EQ_BANDS; i++) {
        const MfEqBand *b = &curve->bands[i];
        if (!isfinite(b->fc) || !isfinite(b->q) || !isfinite(b->gain_db))
            return MF_ERR_INVALID_ARG;
        if (b->type < MF_EQ_TYPE_LOW_SHELF || b->type > MF_EQ_TYPE_ALL_PASS ||
            b->fc <= 0.0 || b->q <= 0.0 || b->gain_db < -60.0 ||
            b->gain_db > 60.0)
            return MF_ERR_INVALID_ARG;
        json_obj_open(&w, NULL);
        json_int(&w, "index", b->index);
        json_str(&w, "type", eq_type_name(b->type));
        json_num(&w, "fc", b->fc);
        json_num(&w, "q", b->q);
        json_num(&w, "gain", b->gain_db);
        json_bool(&w, "on", b->on ? 1 : 0);
        json_obj_close(&w);
    }
    json_arr_close(&w);
    json_bool(&w, "preamp_auto", curve->preamp_auto ? 1 : 0);
    json_num(&w, "preamp_db", curve->preamp_db);
    json_int(&w, "view", curve->view ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "eq.set_curve", doc, op_out);
}

MfError mf_cmd_eq_apply(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "eq.apply", NULL, op_out);
}

MfError mf_cmd_eq_restore(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "eq.restore", NULL, op_out);
}

MfError mf_cmd_route_set_mix(MfClient *mf, int source, int gain_q20,
                             MfOpId *op_out) {
    if (source < 0 || source > 1 || gain_q20 < 0) return MF_ERR_INVALID_ARG;
    char extra[64];
    snprintf(extra, sizeof(extra), "{\"source\":%d,\"gain_q20\":%d}", source,
             gain_q20);
    MfError rc = mf__command(mf, "route.set_mix", extra, op_out);
    if (rc == MF_OK) {
        if (source == 0) mf->view.route.mix_local = gain_q20;
        else mf->view.route.mix_external = gain_q20;
        mf->view.dirty |= MF_DIRTY_ROUTE;
    }
    return rc;
}

MfError mf_cmd_audio_set_mix(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "audio.set_mix", extra, op_out);
}

MfError mf_cmd_audio_set_mix_format(MfClient *mf, int bits, int rate,
                                    MfOpId *op_out) {
    if (bits <= 0 && rate <= 0) return MF_ERR_INVALID_ARG;
    char extra[64];
    size_t used = 0;
    int n;
    extra[used++] = '{';
    if (bits > 0) {
        n = snprintf(extra + used, sizeof(extra) - used, "\"bits\":%d", bits);
        if (n < 0 || (size_t)n >= sizeof(extra) - used)
            return MF_ERR_PROTOCOL;
        used += (size_t)n;
    }
    if (rate > 0) {
        n = snprintf(extra + used, sizeof(extra) - used, "%s\"rate\":%d",
                     bits > 0 ? "," : "", rate);
        if (n < 0 || (size_t)n >= sizeof(extra) - used)
            return MF_ERR_PROTOCOL;
        used += (size_t)n;
    }
    extra[used++] = '}';
    extra[used] = 0;
    return mf__command(mf, "audio.set_mix_format", extra, op_out);
}

MfError mf_cmd_display_set(MfClient *mf, const MfDisplayConfig *config,
                           MfOpId *op_out) {
    if (!config) return MF_ERR_INVALID_ARG;
    char extra[192];
    snprintf(extra, sizeof(extra),
             "{\"hw_accel\":%d,\"home\":%d,\"browser\":%d,\"playlist\":%d,"
             "\"settings\":%d,\"visualizer\":%d}",
             config->hw_accel, config->home, config->browser, config->playlist,
             config->settings, config->visualizer);
    return mf__command(mf, "display.set", extra, op_out);
}

MfError mf_cmd_region_set(MfClient *mf, const char *timezone, int clock_24h,
                          int ntp_auto, MfOpId *op_out) {
    if (!mf) return MF_ERR_INVALID_ARG;
    if ((!timezone || !timezone[0]) && clock_24h < 0 && ntp_auto < 0)
        return MF_ERR_INVALID_ARG;
    char extra[192];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    if (timezone && timezone[0]) json_str(&w, "timezone", timezone);
    if (clock_24h >= 0) json_int(&w, "clock_24h", clock_24h ? 1 : 0);
    if (ntp_auto >= 0) json_int(&w, "ntp_auto", ntp_auto ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    MfError rc = mf__command(mf, "region.set", doc, op_out);
    if (rc == MF_OK) {
        mf->view.region.present = true;
        if (timezone && timezone[0])
            snprintf(mf->view.region.timezone, sizeof(mf->view.region.timezone),
                     "%s", timezone);
        if (clock_24h >= 0) mf->view.region.clock_24h = clock_24h != 0;
        if (ntp_auto >= 0) mf->view.region.ntp_auto = ntp_auto != 0;
        mf->view.dirty |= MF_DIRTY_REGION;
    }
    return rc;
}

MfError mf_cmd_region_set_statusbar_clock(MfClient *mf, bool show,
                                          MfOpId *op_out) {
    if (!mf) return MF_ERR_INVALID_ARG;
    char extra[48];
    snprintf(extra, sizeof(extra), "{\"statusbar_clock\":%d}", show ? 1 : 0);
    MfError rc = mf__command(mf, "region.set", extra, op_out);
    if (rc == MF_OK) {
        mf->view.region.present = true;
        mf->view.region.statusbar_clock = show;
        mf->view.dirty |= MF_DIRTY_REGION;
    }
    return rc;
}

MfError mf_cmd_region_set_locale(MfClient *mf, const char *locale,
                                 MfOpId *op_out) {
    if (!mf || !locale || !locale[0]) return MF_ERR_INVALID_ARG;
    char extra[64];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "locale", locale);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    MfError rc = mf__command(mf, "region.set", doc, op_out);
    if (rc == MF_OK) {
        mf->view.region.present = true;
        snprintf(mf->view.region.locale, sizeof(mf->view.region.locale), "%s",
                 locale);
        mf->view.dirty |= MF_DIRTY_REGION;
    }
    return rc;
}

MfError mf_cmd_region_set_time(MfClient *mf, int64_t epoch_s, MfOpId *op_out) {
    if (!mf || epoch_s <= 0) return MF_ERR_INVALID_ARG;
    char extra[64];
    snprintf(extra, sizeof(extra), "{\"epoch_s\":%lld}", (long long)epoch_s);
    return mf__command(mf, "region.set_time", extra, op_out);
}

MfError mf_cmd_region_ntp_sync(MfClient *mf, MfOpId *op_out) {
    if (!mf) return MF_ERR_INVALID_ARG;
    MfError rc = mf__command(mf, "region.ntp_sync", NULL, op_out);
    if (rc == MF_OK) {
        mf->view.region.ntp_syncing = true;
        mf->view.region.ntp_error[0] = 0;
        mf->view.dirty |= MF_DIRTY_REGION;
    }
    return rc;
}

const MfSettingsSchema *mf_settings_schema(const MfClient *mf) {
    return mf ? &mf->view.settings : NULL;
}

MfError mf_settings_refresh(MfClient *mf) {
    if (!mf) return MF_ERR_INVALID_ARG;
    MfError rc = mf__enqueue_read_kind(mf, MF_REQ_SETTINGS, 0,
                                       "settings.schema", "{}");
    if (rc == MF_OK && mf->tp_open) mf->refresh_pending = true;
    return rc;
}

MfError mf_cmd_settings_set(MfClient *mf, const char *key, int value,
                            MfOpId *op_out) {
    if (!key || !key[0]) return MF_ERR_INVALID_ARG;
    char extra[192];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "key", key);
    json_int(&w, "value", value);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "settings.set", doc, op_out);
}

static bool ack_event_ok(const char *event) {
    return event && (!strcmp(event, "power.screen_off") ||
                     !strcmp(event, "power.screen_on") ||
                     !strcmp(event, "power.suspend_resume"));
}

MfError mf_ack_screen(MfClient *mf, const char *event, uint32_t ack_id) {
    if (!ack_event_ok(event) || ack_id == 0) return MF_ERR_INVALID_ARG;
    char params[96];
    snprintf(params, sizeof(params), "{\"event\":\"%s\",\"id\":%u}", event,
             ack_id);
    return mf__read_call(mf, "frontend.ack", params);
}

MfError mf_ack_suspend_resume(MfClient *mf, uint32_t ack_id) {
    return mf_ack_screen(mf, "power.suspend_resume", ack_id);
}
