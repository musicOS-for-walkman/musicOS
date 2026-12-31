/* frontend/src/mf_domains.c - peripheral views, their refresh events and the
 * settings schema projection (ADR-0100 Phase 1b).
 *
 * Split out of mf_view.c for the A10 line ceiling.  These parsers fill either
 * the committed view (runtime refresh) or the staging view (shadow resync);
 * the caller decides which one through mf__apply_domain().
 */
#include "mf_internal.h"

#include <stdio.h>
#include <string.h>

static int32_t json_i32(const JsonVal *obj, const char *key, int32_t dflt) {
    return (int32_t)json_int_or(json_get(obj, key), dflt);
}

static int64_t json_i64(const JsonVal *obj, const char *key, int64_t dflt) {
    return (int64_t)json_int_or(json_get(obj, key), dflt);
}

static bool json_boolv(const JsonVal *obj, const char *key, bool dflt) {
    const JsonVal *v = json_get(obj, key);
    if (!v) return dflt;
    if (v->type == JSON_BOOL) return v->bval != 0;
    if (v->type == JSON_NUM) return v->num != 0;
    return dflt;
}

static double json_numv(const JsonVal *obj, const char *key, double dflt) {
    return json_num_or(json_get(obj, key), dflt);
}

static MfView *active_view(MfClient *mf) {
    if (mf->sync == MF_SYNC_SYNCING || mf->sync == MF_SYNC_RESYNCING)
        return &mf->staging;
    return &mf->view;
}

void mf__parse_queue(const JsonVal *obj, MfQueueView *out, int *order,
                     int *order_count, int order_cap) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->count = json_i32(obj, "count", out->count);
    out->pos = json_i32(obj, "pos", out->pos);
    out->custom = json_i32(obj, "custom", out->custom);
    out->generation = (uint32_t)json_i64(obj, "generation", out->generation);
    out->epoch = (uint64_t)json_i64(obj, "epoch", (int64_t)out->epoch);
    out->shuffled = json_boolv(obj, "shuffled", out->shuffled);
    mf__json_str(json_get(obj, "label"), out->label, sizeof(out->label));
    const JsonVal *org = json_get(obj, "origin");
    if (org && org->type == JSON_OBJ) {
        memset(&out->origin, 0, sizeof(out->origin));
        out->origin.kind = json_i32(org, "kind", 0);
        mf__json_str(json_get(org, "arg"), out->origin.arg,
                     sizeof(out->origin.arg));
        mf__json_str(json_get(org, "arg2"), out->origin.arg2,
                     sizeof(out->origin.arg2));
        out->origin.scroll_y = json_i32(org, "scroll_y", 0);
        out->origin.parent_scroll_y = json_i32(org, "parent_scroll_y", 0);
        mf__json_str(json_get(org, "trail"), out->origin.trail,
                     sizeof(out->origin.trail));
    }
    const JsonVal *rows = json_get(obj, "order");
    if (rows && rows->type == JSON_ARR && order) {
        int n = 0;
        for (const JsonVal *v = rows->child; v && n < order_cap; v = v->next) {
            if (v->type != JSON_NUM) continue;
            order[n++] = (int)v->num;
        }
        *order_count = n;
    }
}

void mf__parse_route(const JsonVal *obj, MfRouteView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    mf__json_str(json_get(obj, "pcm"), out->pcm, sizeof(out->pcm));
    mf__json_str(json_get(obj, "bt_output"), out->bt_output,
                 sizeof(out->bt_output));
    out->headphone = json_boolv(obj, "headphone", out->headphone);
    out->external = json_boolv(obj, "external", out->external);
    out->sink_mode = json_i32(obj, "sink_mode", out->sink_mode);
    const JsonVal *mix = json_get(obj, "mix");
    if (mix && mix->type == JSON_OBJ) {
        out->mix_local = json_i32(mix, "local", out->mix_local);
        out->mix_external = json_i32(mix, "external", out->mix_external);
    }
    out->mix_active = json_boolv(obj, "mix_active", false);
    out->mix_bits = (int32_t)json_int_or(json_get(obj, "mix_bits"), 0);
    out->mix_rate = (int32_t)json_int_or(json_get(obj, "mix_rate"), 0);
}

static void parse_storage(const JsonVal *obj, MfStorageView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->sd_present = json_boolv(obj, "sd_present", out->sd_present);
    out->sd_mounted = json_boolv(obj, "sd_mounted", out->sd_mounted);
    out->auto_mount = json_i32(obj, "auto_mount", out->auto_mount);
    out->adbd_running = json_boolv(obj, "adbd_running", out->adbd_running);
    out->usb_present = json_boolv(obj, "usb_present", out->usb_present);
    out->ums_supported =
        json_boolv(obj, "ums_supported", out->ums_supported);
    out->ums_active = json_boolv(obj, "ums_active", out->ums_active);
    const JsonVal *sd = json_get(obj, "sd");
    out->used_bytes = json_i64(sd, "used", out->used_bytes);
    out->total_bytes = json_i64(sd, "total", out->total_bytes);
    const JsonVal *in = json_get(obj, "internal");
    out->internal_used_bytes =
        json_i64(in, "used", out->internal_used_bytes);
    out->internal_total_bytes =
        json_i64(in, "total", out->internal_total_bytes);
}

static void parse_opt_usage(const JsonVal *obj, MfOptUsageView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->available = json_boolv(obj, "available", false);
    mf__json_str(json_get(obj, "root"), out->root, sizeof(out->root));
    out->total_bytes = json_i64(obj, "total_bytes", 0);
    out->used_bytes = json_i64(obj, "used_bytes", 0);
    out->free_bytes = json_i64(obj, "free_bytes", 0);
    out->firmware_bytes = json_i64(obj, "firmware_bytes", 0);
    out->cache_bytes = json_i64(obj, "cache_bytes", 0);
    out->library_bytes = json_i64(obj, "library_bytes", 0);
    out->addons_bytes = json_i64(obj, "addons_bytes", 0);
    out->settings_bytes = json_i64(obj, "settings_bytes", 0);
    out->system_bytes = json_i64(obj, "system_bytes", 0);
}

static void parse_bt(const JsonVal *obj, MfBtView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    mf__json_str(json_get(obj, "state"), out->state, sizeof(out->state));
    out->powered = json_boolv(obj, "powered", out->powered);
    out->pairable = json_boolv(obj, "pairable", out->pairable);
    out->discoverable = json_boolv(obj, "discoverable", out->discoverable);
    out->discovering = json_boolv(obj, "discovering", out->discovering);
    mf__json_str(json_get(obj, "adapter"), out->adapter,
                 sizeof(out->adapter));
    mf__json_str(json_get(obj, "adapter_name"), out->adapter_name,
                 sizeof(out->adapter_name));
    mf__json_str(json_get(obj, "current"), out->current,
                 sizeof(out->current));
    mf__json_str(json_get(obj, "source_addr"), out->source_addr,
                 sizeof(out->source_addr));
    out->source_connected =
        json_boolv(obj, "source_connected", out->source_connected);
    mf__json_str(json_get(obj, "codec"), out->codec, sizeof(out->codec));
    mf__json_str(json_get(obj, "available_codecs"), out->available_codecs,
                 sizeof(out->available_codecs));
    mf__json_str(json_get(obj, "preferred_codec"), out->preferred_codec,
                 sizeof(out->preferred_codec));
    mf__json_str(json_get(obj, "ldac_quality"), out->ldac_quality,
                 sizeof(out->ldac_quality));
    out->auto_off_s = json_i32(obj, "auto_off_s", out->auto_off_s);
    out->sample_rate = json_i32(obj, "sample_rate", out->sample_rate);
    out->delay_ms = json_i32(obj, "delay_ms", out->delay_ms);
    out->volume = json_i32(obj, "volume", out->volume);
    out->volume_valid = json_boolv(obj, "volume_valid", out->volume_valid);
    out->sink_connected =
        json_boolv(obj, "sink_connected", out->sink_connected);
    out->sink_running = json_boolv(obj, "sink_running", out->sink_running);
    mf__json_str(json_get(obj, "sink_addr"), out->sink_addr,
                 sizeof(out->sink_addr));
    mf__json_str(json_get(obj, "sink_codec"), out->sink_codec,
                 sizeof(out->sink_codec));
    mf__json_str(json_get(obj, "addon_pending"), out->addon_pending,
                 sizeof(out->addon_pending));
    mf__json_str(json_get(obj, "addon_file"), out->addon_file,
                 sizeof(out->addon_file));
    out->addon_size = json_i64(obj, "addon_size", 0);
    out->addon_busy = json_boolv(obj, "addon_busy", false);
    mf__json_str(json_get(obj, "addon_result"), out->addon_result,
                 sizeof(out->addon_result));
    out->addon_result_seq = json_i32(obj, "addon_result_seq", out->addon_result_seq);
    mf__json_str(json_get(obj, "addon_error"), out->addon_error,
                 sizeof(out->addon_error));
    mf__json_str(json_get(obj, "error"), out->error, sizeof(out->error));
    const JsonVal *devs = json_get(obj, "devices");
    int n = 0;
    if (devs && devs->type == JSON_ARR) {
        for (const JsonVal *d = devs->child; d && n < MF_MAX_BT_DEVICES;
             d = d->next) {
            MfBtDevice *dev = &out->devices[n];
            memset(dev, 0, sizeof(*dev));
            mf__json_str(json_get(d, "address"), dev->address,
                         sizeof(dev->address));
            mf__json_str(json_get(d, "name"), dev->name, sizeof(dev->name));
            dev->paired = json_boolv(d, "paired", false);
            dev->connected = json_boolv(d, "connected", false);
            dev->a2dp_sink = json_boolv(d, "a2dp_sink", false);
            dev->a2dp_source = json_boolv(d, "a2dp_source", false);
            dev->rssi = json_i32(d, "rssi", 0);
            n++;
        }
    }
    out->device_count = n;
}

static void parse_btsink(const JsonVal *obj, MfBtSinkView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->available = json_boolv(obj, "available", out->available);
    mf__json_str(json_get(obj, "state"), out->state, sizeof(out->state));
    mf__json_str(json_get(obj, "device"), out->device, sizeof(out->device));
    mf__json_str(json_get(obj, "address"), out->address,
                 sizeof(out->address));
    mf__json_str(json_get(obj, "codec"), out->codec, sizeof(out->codec));
    mf__json_str(json_get(obj, "title"), out->title, sizeof(out->title));
    mf__json_str(json_get(obj, "artist"), out->artist, sizeof(out->artist));
    mf__json_str(json_get(obj, "album"), out->album, sizeof(out->album));
    mf__json_str(json_get(obj, "play_status"), out->play_status,
                 sizeof(out->play_status));
    out->position_ms = json_i32(obj, "position_ms", out->position_ms);
    out->duration_ms = json_i32(obj, "duration_ms", out->duration_ms);
    out->sample_rate = json_i32(obj, "sample_rate", out->sample_rate);
    out->channels = json_i32(obj, "channels", out->channels);
    out->buffer_ms = json_i32(obj, "buffer_ms", out->buffer_ms);
    out->delay_ms = json_i32(obj, "delay_ms", out->delay_ms);
    out->dropped = json_i32(obj, "dropped", out->dropped);
    out->xrun = json_i32(obj, "xrun", out->xrun);
    out->uptime_s = json_i32(obj, "uptime_s", out->uptime_s);
    out->data_mb = json_i32(obj, "data_mb", out->data_mb);
    out->level = json_i32(obj, "level", out->level);
    out->playing = json_boolv(obj, "playing", out->playing);
    mf__json_str(json_get(obj, "error"), out->error, sizeof(out->error));
    mf__json_str(json_get(obj, "adapter_name"), out->adapter_name,
                 sizeof(out->adapter_name));
    out->discoverable = json_boolv(obj, "discoverable", out->discoverable);
    out->transport_ready =
        json_boolv(obj, "transport_ready", out->transport_ready);
    out->endpoint_ready =
        json_boolv(obj, "endpoint_ready", out->endpoint_ready);
    out->bluealsa_present =
        json_boolv(obj, "bluealsa_present", out->bluealsa_present);
    const JsonVal *peers = json_get(obj, "peers");
    int n = 0;
    if (peers && peers->type == JSON_ARR) {
        for (const JsonVal *p = peers->child; p && n < MF_MAX_BTSINK_PEERS;
             p = p->next) {
            MfBtSinkPeer *peer = &out->peers[n];
            memset(peer, 0, sizeof(*peer));
            mf__json_str(json_get(p, "name"), peer->name, sizeof(peer->name));
            mf__json_str(json_get(p, "address"), peer->address,
                         sizeof(peer->address));
            peer->connected = json_boolv(p, "connected", false);
            n++;
        }
    }
    out->peer_count = n;
}

static void parse_usbdac(const JsonVal *obj, MfUsbDacView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->available = json_boolv(obj, "available", out->available);
    mf__json_str(json_get(obj, "state"), out->state, sizeof(out->state));
    mf__json_str(json_get(obj, "host"), out->host, sizeof(out->host));
    out->usb_speed = json_i32(obj, "usb_speed", out->usb_speed);
    out->uptime_s = json_i32(obj, "uptime_s", out->uptime_s);
    out->charging = json_boolv(obj, "charging", out->charging);
    out->rate = json_i32(obj, "rate", out->rate);
    out->bits = json_i32(obj, "bits", out->bits);
    out->channels = json_i32(obj, "channels", out->channels);
    mf__json_str(json_get(obj, "format"), out->format, sizeof(out->format));
    out->buffer_ms = json_i32(obj, "buffer_ms", out->buffer_ms);
    out->latency_ms = json_i32(obj, "latency_ms", out->latency_ms);
    out->level = json_i32(obj, "level", out->level);
    out->xrun = json_i32(obj, "xrun", out->xrun);
    out->data_mb = json_i32(obj, "data_mb", out->data_mb);
    mf__json_str(json_get(obj, "alt"), out->alt, sizeof(out->alt));
    mf__json_str(json_get(obj, "endpoint"), out->endpoint,
                 sizeof(out->endpoint));
    mf__json_str(json_get(obj, "host_detail"), out->host_detail,
                 sizeof(out->host_detail));
    mf__json_str(json_get(obj, "error"), out->error, sizeof(out->error));
}

static MfEqBandType eq_type_from_name(const char *name) {
    if (!strcmp(name, "low_shelf")) return MF_EQ_TYPE_LOW_SHELF;
    if (!strcmp(name, "high_shelf")) return MF_EQ_TYPE_HIGH_SHELF;
    if (!strcmp(name, "notch")) return MF_EQ_TYPE_NOTCH;
    if (!strcmp(name, "all_pass")) return MF_EQ_TYPE_ALL_PASS;
    return MF_EQ_TYPE_PEAK;
}

void mf__parse_eq(const JsonVal *obj, MfEqView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->available = json_boolv(obj, "available", out->available);
    out->state = json_i32(obj, "state", out->state);
    if (json_get(obj, "message"))
        mf__json_str(json_get(obj, "message"), out->message,
                     sizeof(out->message));
    out->has_stock = json_boolv(obj, "has_stock", out->has_stock);
    out->applied_comp_db =
        json_numv(obj, "applied_comp_db", out->applied_comp_db);
    out->family = json_i32(obj, "family", out->family);
    out->view = json_i32(obj, "view", out->view);
    out->preamp_auto = json_boolv(obj, "preamp_auto", out->preamp_auto);
    out->preamp_db = json_numv(obj, "preamp_db", out->preamp_db);
    out->dirty = json_boolv(obj, "dirty", out->dirty);
    const JsonVal *bands = json_get(obj, "bands");
    int n = 0;
    if (bands && bands->type == JSON_ARR) {
        for (const JsonVal *b = bands->child; b && n < MF_EQ_BANDS;
             b = b->next) {
            MfEqBand *band = &out->bands[n];
            char type[16] = "";
            band->index = json_i32(b, "index", n);
            mf__json_str(json_get(b, "type"), type, sizeof(type));
            band->type = eq_type_from_name(type);
            band->fc = json_numv(b, "fc", band->fc);
            band->q = json_numv(b, "q", band->q);
            band->gain_db = json_numv(b, "gain", band->gain_db);
            band->on = json_boolv(b, "on", band->on);
            n++;
        }
    }
    out->band_count = n;
}

static void parse_power_config(const JsonVal *obj, MfPowerConfigView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    MfPowerConfig *c = &out->config;
    c->dim_after_s = json_i32(obj, "dim_after_s", c->dim_after_s);
    c->screen_off_after_s = json_i32(obj, "screen_off_after_s",
                                     c->screen_off_after_s);
    c->screen_off_on_power_s = json_i32(obj, "screen_off_on_power_s",
                                       c->screen_off_on_power_s);
    c->auto_shutdown_s = json_i32(obj, "auto_shutdown_s",
                                  c->auto_shutdown_s);
    c->playback_counts_as_activity =
        json_i32(obj, "playback_counts_as_activity",
                 c->playback_counts_as_activity);
    c->auto_suspend = json_i32(obj, "auto_suspend", c->auto_suspend);
    c->long_press_ms = json_i32(obj, "long_press_ms", c->long_press_ms);
    c->perf_mode = json_i32(obj, "perf_mode", c->perf_mode);
    c->backlight_pct = json_i32(obj, "backlight_pct", c->backlight_pct);
    c->vis_high_fps = json_i32(obj, "vis_high_fps", c->vis_high_fps);
    c->vis_keep_awake = json_i32(obj, "vis_keep_awake", c->vis_keep_awake);
    c->low_battery_warn_pct = json_i32(obj, "low_battery_warn_pct",
                                      c->low_battery_warn_pct);
    c->low_battery_off_pct = json_i32(obj, "low_battery_off_pct",
                                     c->low_battery_off_pct);
    c->low_battery_off_mv = json_i32(obj, "low_battery_off_mv",
                                    c->low_battery_off_mv);
    c->low_battery_off_delay_s = json_i32(obj, "low_battery_off_delay_s",
                                         c->low_battery_off_delay_s);
}

static void parse_display(const JsonVal *obj, MfDisplayView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->config.hw_accel = json_i32(obj, "hw_accel", out->config.hw_accel);
    out->config.home = json_i32(obj, "home", out->config.home);
    out->config.browser = json_i32(obj, "browser", out->config.browser);
    out->config.playlist = json_i32(obj, "playlist", out->config.playlist);
    out->config.settings = json_i32(obj, "settings", out->config.settings);
    out->config.visualizer =
        json_i32(obj, "visualizer", out->config.visualizer);
}

static void parse_region(const JsonVal *obj, MfRegionView *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    mf__json_str(json_get(obj, "timezone"), out->timezone,
                 sizeof(out->timezone));
    if (json_get(obj, "locale"))
        mf__json_str(json_get(obj, "locale"), out->locale,
                     sizeof(out->locale));
    else if (!out->locale[0])
        snprintf(out->locale, sizeof(out->locale), "en_US");
    out->clock_24h = json_boolv(obj, "clock_24h", true);
    out->statusbar_clock = json_boolv(obj, "statusbar_clock", true);
    out->ntp_auto = json_boolv(obj, "ntp_auto", true);
    out->ntp_syncing = json_boolv(obj, "ntp_syncing", false);
    out->ntp_last_ok = json_i64(obj, "ntp_last_ok", out->ntp_last_ok);
    if (json_get(obj, "ntp_error"))
        mf__json_str(json_get(obj, "ntp_error"), out->ntp_error,
                     sizeof(out->ntp_error));
    else
        out->ntp_error[0] = 0;
}

static MfSettingType setting_type(const char *name) {
    if (!strcmp(name, "bool")) return MF_SETTING_BOOL;
    if (!strcmp(name, "enum")) return MF_SETTING_ENUM;
    return MF_SETTING_INT;
}

static void parse_settings(const JsonVal *obj, MfSettingsSchema *out) {
    if (!obj || obj->type != JSON_OBJ) return;
    const JsonVal *arr = json_get(obj, "settings");
    if (!arr || arr->type != JSON_ARR) return;
    out->present = true;
    int n = 0;
    for (const JsonVal *it = arr->child; it && n < MF_MAX_SETTINGS;
         it = it->next) {
        MfSettingItem *item = &out->items[n];
        memset(item, 0, sizeof(*item));
        char type[16] = "";
        mf__json_str(json_get(it, "group"), item->group,
                     sizeof(item->group));
        mf__json_str(json_get(it, "key"), item->key, sizeof(item->key));
        mf__json_str(json_get(it, "title"), item->title, sizeof(item->title));
        mf__json_str(json_get(it, "type"), type, sizeof(type));
        item->type = setting_type(type);
        item->min = json_i32(it, "min", 0);
        item->max = json_i32(it, "max", 0);
        item->value = json_i32(it, "value", 0);
        const JsonVal *vals = json_get(it, "values");
        const JsonVal *labels = json_get(it, "labels");
        int k = 0;
        if (vals && vals->type == JSON_ARR) {
            const JsonVal *lv = labels && labels->type == JSON_ARR
                                    ? labels->child
                                    : NULL;
            for (const JsonVal *v = vals->child;
                 v && k < MF_MAX_SETTING_VALUES; v = v->next, k++) {
                item->values[k] = (int32_t)json_int_or(v, 0);
                if (lv) {
                    mf__json_str(lv, item->labels[k],
                                 sizeof(item->labels[k]));
                    lv = lv->next;
                }
            }
        }
        item->value_count = k;
        n++;
    }
    out->count = n;
}

void mf__apply_settings(MfClient *mf, const JsonVal *root) {
    if (!root || root->type != JSON_OBJ) return;
    MfView *v = active_view(mf);
    parse_settings(root, &v->settings);
    v->dirty |= MF_DIRTY_SETTINGS;
    mf__emit_ext(mf, MF_EXT_SETTINGS, MF_DIRTY_SETTINGS);
}

void mf__emit_ext(MfClient *mf, MfExtDomain domain, MfDirtyFlags dirty) {
    if (mf->sync != MF_SYNC_ONLINE) return;
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_EXT_STATUS;
    ev.seq = mf->view.seq;
    ev.u.ext.domain = domain;
    ev.u.ext.dirty = dirty;
    mf__emit(mf, &ev);
}

void mf__apply_domain(MfClient *mf, MfReqKind kind, const JsonVal *root,
                      const JsonVal *errv) {
    if (!root || root->type != JSON_OBJ || errv) return;
    MfView *v = active_view(mf);
    switch (kind) {
    case MF_REQ_ROUTE:
        mf__parse_route(root, &v->route);
        v->dirty |= MF_DIRTY_ROUTE;
        if (mf->sync == MF_SYNC_ONLINE) {
            MfEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = MF_EV_ROUTE_CHANGED;
            ev.seq = mf->view.seq;
            ev.u.route.route = v->route;
            mf__emit(mf, &ev);
        }
        break;
    case MF_REQ_STORAGE:
        parse_storage(root, &v->storage);
        v->dirty |= MF_DIRTY_STORAGE;
        mf__emit_ext(mf, MF_EXT_STORAGE, MF_DIRTY_STORAGE);
        break;
    case MF_REQ_OPT_USAGE:
        parse_opt_usage(root, &v->opt_usage);
        v->dirty |= MF_DIRTY_OPT_USAGE;
        mf__emit_ext(mf, MF_EXT_OPT_USAGE, MF_DIRTY_OPT_USAGE);
        break;
    case MF_REQ_BT:
        parse_bt(root, &v->bt);
        v->dirty |= MF_DIRTY_BT;
        if (mf->sync == MF_SYNC_ONLINE) {
            MfEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = MF_EV_BT_CHANGED;
            ev.seq = mf->view.seq;
            ev.u.bt.bt = v->bt;
            mf__emit(mf, &ev);
        }
        break;
    case MF_REQ_WIFI:
        mf__parse_wifi(root, &v->wifi);
        v->dirty |= MF_DIRTY_WIFI;
        mf__emit_ext(mf, MF_EXT_WIFI, MF_DIRTY_WIFI);
        break;
    case MF_REQ_AIRPLAY:
        mf__parse_airplay(root, &v->airplay);
        v->dirty |= MF_DIRTY_AIRPLAY;
        mf__emit_ext(mf, MF_EXT_AIRPLAY, MF_DIRTY_AIRPLAY);
        break;
    case MF_REQ_WEB:
        mf__parse_web(root, &v->web);
        v->dirty |= MF_DIRTY_WEB;
        mf__emit_ext(mf, MF_EXT_WEB, MF_DIRTY_WEB);
        break;
    case MF_REQ_BTSINK:
        parse_btsink(root, &v->btsink);
        v->dirty |= MF_DIRTY_BTSINK;
        mf__emit_ext(mf, MF_EXT_BTSINK, MF_DIRTY_BTSINK);
        break;
    case MF_REQ_USBDAC:
        parse_usbdac(root, &v->usbdac);
        v->dirty |= MF_DIRTY_USBDAC;
        mf__emit_ext(mf, MF_EXT_USBDAC, MF_DIRTY_USBDAC);
        break;
    case MF_REQ_EQ:
        mf__parse_eq(root, &v->eq);
        v->dirty |= MF_DIRTY_EQ;
        mf__emit_ext(mf, MF_EXT_EQ, MF_DIRTY_EQ);
        break;
    case MF_REQ_DISPLAY:
        parse_display(root, &v->display);
        v->dirty |= MF_DIRTY_DISPLAY;
        mf__emit_ext(mf, MF_EXT_DISPLAY, MF_DIRTY_DISPLAY);
        break;
    case MF_REQ_REGION:
        parse_region(root, &v->region);
        v->dirty |= MF_DIRTY_REGION;
        mf__emit_ext(mf, MF_EXT_REGION, MF_DIRTY_REGION);
        break;
    case MF_REQ_POWER_CONFIG:
        parse_power_config(root, &v->power_config);
        v->dirty |= MF_DIRTY_POWER;
        break;
    default:
        break;
    }
}

/* ---- events ---------------------------------------------------------- */
