/* app/ctl_view.c - `musicos-ctl --status`: one committed MfView as JSON.
 *
 * Reads only mf_view()/mf_lib_* (pure memory) after mf_tick() has refreshed
 * the peripheral domains; never issues a request of its own (ADR-0100 D2).
 */
#include "ctl_view.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <poll.h>

#include <wire/json.h>

#include "ctl_names.h"

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ---- --status: project the committed MfView as JSON ------------------- */

static void write_commit(JsonWriter *w, const char *key,
                         const MfCommitPoint *cp) {
    json_obj_open(w, key);
    json_str(w, "daemon_instance", cp->daemon_instance);
    json_int(w, "library_generation", cp->library_generation);
    json_int(w, "queue_epoch", (long long)cp->queue_epoch);
    json_obj_close(w);
}

/* Every peripheral domain is refreshed by mf_tick() with a throttled read, so
 * a status snapshot is only complete once each view section has been seen. */
static bool status_complete(const MfView *v) {
    return v->sync_state == MF_SYNC_ONLINE && v->power.present &&
           v->route.present && v->storage.present && v->bt.present &&
           v->btsink.present && v->usbdac.present && v->eq.present &&
           v->display.present && v->settings.present;
}

static void pump_until_ready(MfClient *mf, int budget_ms) {
    uint64_t deadline = now_ms() + (uint64_t)budget_ms;
    for (;;) {
        if (status_complete(mf_view(mf))) break;
        if ((int64_t)(now_ms() - deadline) >= 0) break;
        int fd = mf_poll_fd(mf);
        if (fd >= 0) {
            struct pollfd pf;
            pf.fd = fd;
            pf.events = POLLIN;
            pf.revents = 0;
            poll(&pf, 1, 20);
        } else {
            struct timespec ts = { 0, 10 * 1000 * 1000L };
            nanosleep(&ts, NULL);
        }
        mf_tick(mf);
    }
    mf_tick(mf);
}

int ctl_view_status(MfClient *mf) {
    /* The initial commit covers state + library; the peripherals arrive
     * through mf_tick()'s throttled refresh, so give them a bounded window. */
    pump_until_ready(mf, 3000);
    const MfView *v = mf_view(mf);
    const MfHelloInfo *hi = mf_hello_info(mf);
    const size_t cap = 64 * 1024;
    char *buf = malloc(cap);
    if (!buf) {
        fprintf(stderr, "musicos-ctl: out of memory\n");
        return 1;
    }
    JsonWriter w;
    json_init(&w, buf, cap);
    json_obj_open(&w, NULL);
    json_str(&w, "client", "musicos-ctl");
    json_str(&w, "sync_state", ctl_sync_name(v->sync_state));
    json_bool(&w, "connected", mf_connected(mf));
    json_str(&w, "device", hi ? hi->device : "");
    json_int(&w, "protocol_version", hi ? hi->protocol_version : 0);
    json_obj_open(&w, "panel");
    json_int(&w, "width", hi ? hi->panel_width : 0);
    json_int(&w, "height", hi ? hi->panel_height : 0);
    json_obj_close(&w);
    json_int(&w, "capabilities", hi ? (long long)hi->capabilities : 0);
    write_commit(&w, "session_generation", &v->commit);
    json_int(&w, "view_seq", (long long)v->seq);

    json_obj_open(&w, "playback");
    json_int(&w, "song", v->playback.song);
    json_str(&w, "title", v->playback.title);
    json_str(&w, "artist", v->playback.artist);
    json_str(&w, "album", v->playback.album);
    json_str(&w, "path", v->playback.path);
    json_str(&w, "mode", ctl_mode_name(v->playback.mode));
    json_bool(&w, "playing", v->playback.playing);
    json_bool(&w, "seeking", v->playback.seeking);
    json_int(&w, "position_ms", v->playback.position_ms);
    json_int(&w, "duration_ms", v->playback.duration_ms);
    json_obj_close(&w);

    json_obj_open(&w, "queue");
    json_int(&w, "count", v->queue.count);
    json_int(&w, "pos", v->queue.pos);
    json_int(&w, "custom", v->queue.custom);
    json_bool(&w, "shuffled", v->queue.shuffled);
    json_str(&w, "label", v->queue.label);
    json_int(&w, "generation", v->queue.generation);
    json_int(&w, "epoch", (long long)v->queue.epoch);
    json_obj_close(&w);

    json_obj_open(&w, "volume");
    json_int(&w, "value", v->volume.value);
    json_bool(&w, "loudness", v->volume.loudness);
    json_bool(&w, "mix_active", v->volume.mix_active);
    json_obj_close(&w);

    json_obj_open(&w, "power");
    json_bool(&w, "present", v->power.present);
    json_str(&w, "state", v->power.state);
    json_int(&w, "backlight", v->power.backlight);
    json_int(&w, "battery_capacity", v->power.battery_capacity);
    json_int(&w, "battery_mv", v->power.battery_mv);
    json_bool(&w, "charging", v->power.charging);
    json_bool(&w, "screen_on", v->power.screen_on);
    json_bool(&w, "suspend_pending", v->power.suspend_pending);
    json_obj_close(&w);

    json_obj_open(&w, "library");
    json_int(&w, "tracks", (long long)mf_lib_track_count(mf));
    json_int(&w, "visible", (long long)mf_lib_visible_count(mf));
    json_bool(&w, "scanning", mf_lib_scanning(mf));
    json_int(&w, "generation", (long long)mf_lib_generation(mf));
    json_obj_close(&w);

    json_obj_open(&w, "route");
    json_bool(&w, "present", v->route.present);
    json_str(&w, "pcm", v->route.pcm);
    json_str(&w, "bt_output", v->route.bt_output);
    json_bool(&w, "headphone", v->route.headphone);
    json_bool(&w, "external", v->route.external);
    json_int(&w, "sink_mode", v->route.sink_mode);
    json_int(&w, "mix_local", v->route.mix_local);
    json_int(&w, "mix_external", v->route.mix_external);
    json_obj_close(&w);

    json_obj_open(&w, "storage");
    json_bool(&w, "present", v->storage.present);
    json_bool(&w, "sd_present", v->storage.sd_present);
    json_bool(&w, "sd_mounted", v->storage.sd_mounted);
    json_int(&w, "auto_mount", v->storage.auto_mount);
    json_bool(&w, "adbd_running", v->storage.adbd_running);
    json_bool(&w, "usb_present", v->storage.usb_present);
    json_bool(&w, "ums_supported", v->storage.ums_supported);
    json_bool(&w, "ums_active", v->storage.ums_active);
    json_int(&w, "used_bytes", v->storage.used_bytes);
    json_int(&w, "total_bytes", v->storage.total_bytes);
    json_obj_close(&w);

    json_obj_open(&w, "bluetooth");
    json_bool(&w, "present", v->bt.present);
    json_str(&w, "state", v->bt.state);
    json_bool(&w, "powered", v->bt.powered);
    json_str(&w, "current", v->bt.current);
    json_str(&w, "codec", v->bt.codec);
    json_int(&w, "sample_rate", v->bt.sample_rate);
    json_int(&w, "delay_ms", v->bt.delay_ms);
    json_int(&w, "device_count", v->bt.device_count);
    json_str(&w, "error", v->bt.error);
    json_obj_close(&w);

    json_obj_open(&w, "wifi");
    json_bool(&w, "present", v->wifi.present);
    json_bool(&w, "available", v->wifi.available);
    json_str(&w, "state", v->wifi.state);
    json_bool(&w, "powered", v->wifi.powered);
    json_bool(&w, "connected", v->wifi.connected);
    json_bool(&w, "keep_awake", v->wifi.keep_awake);
    json_bool(&w, "ssh_enabled", v->wifi.ssh_enabled);
    json_bool(&w, "ssh_running", v->wifi.ssh_running);
    json_str(&w, "ssid", v->wifi.ssid);
    json_str(&w, "ip", v->wifi.ip);
    json_str(&w, "mac", v->wifi.mac);
    json_int(&w, "rssi", v->wifi.rssi);
    json_int(&w, "network_count", v->wifi.network_count);
    json_str(&w, "error", v->wifi.error);
    json_obj_close(&w);

    json_obj_open(&w, "airplay");
    json_bool(&w, "present", v->airplay.present);
    json_bool(&w, "available", v->airplay.available);
    json_str(&w, "state", v->airplay.state);
    json_bool(&w, "enabled", v->airplay.enabled);
    json_bool(&w, "scanning", v->airplay.scanning);
    json_bool(&w, "connecting", v->airplay.connecting);
    json_bool(&w, "connected", v->airplay.connected);
    json_bool(&w, "streaming", v->airplay.streaming);
    json_str(&w, "current_id", v->airplay.current_id);
    json_str(&w, "current_name", v->airplay.current_name);
    json_str(&w, "current_ip", v->airplay.current_ip);
    json_int(&w, "current_port", v->airplay.current_port);
    json_str(&w, "codec", v->airplay.codec);
    json_int(&w, "sample_rate", v->airplay.sample_rate);
    json_int(&w, "device_count", v->airplay.device_count);
    json_str(&w, "error", v->airplay.error);
    json_obj_close(&w);

    json_obj_open(&w, "web");
    json_bool(&w, "present", v->web.present);
    json_bool(&w, "available", v->web.available);
    json_str(&w, "mode", v->web.mode);
    json_bool(&w, "running", v->web.running);
    json_bool(&w, "high_security", v->web.high_security);
    json_int(&w, "port", v->web.port);
    json_str(&w, "lan_ip", v->web.lan_ip);
    json_str(&w, "hostname", v->web.hostname);
    json_str(&w, "url", v->web.url);
    json_str(&w, "mdns_url", v->web.mdns_url);
    json_bool(&w, "pair_active", v->web.pair_active);
    json_int(&w, "pair_remaining_s", v->web.pair_remaining_s);
    json_bool(&w, "confirm_pending", v->web.confirm_pending);
    json_bool(&w, "lease_active", v->web.lease_active);
    json_bool(&w, "quiescing", v->web.quiescing);
    json_str(&w, "error", v->web.error);
    json_obj_close(&w);

    json_obj_open(&w, "btsink");
    json_bool(&w, "present", v->btsink.present);
    json_bool(&w, "available", v->btsink.available);
    json_str(&w, "state", v->btsink.state);
    json_str(&w, "device", v->btsink.device);
    json_str(&w, "codec", v->btsink.codec);
    json_bool(&w, "playing", v->btsink.playing);
    json_int(&w, "peer_count", v->btsink.peer_count);
    json_str(&w, "error", v->btsink.error);
    json_obj_close(&w);

    json_obj_open(&w, "usbdac");
    json_bool(&w, "present", v->usbdac.present);
    json_bool(&w, "available", v->usbdac.available);
    json_str(&w, "state", v->usbdac.state);
    json_str(&w, "host", v->usbdac.host);
    json_int(&w, "rate", v->usbdac.rate);
    json_int(&w, "bits", v->usbdac.bits);
    json_int(&w, "channels", v->usbdac.channels);
    json_str(&w, "error", v->usbdac.error);
    json_obj_close(&w);

    json_obj_open(&w, "eq");
    json_bool(&w, "present", v->eq.present);
    json_bool(&w, "available", v->eq.available);
    json_int(&w, "state", v->eq.state);
    json_str(&w, "message", v->eq.message);
    json_bool(&w, "has_stock", v->eq.has_stock);
    json_num(&w, "applied_comp_db", v->eq.applied_comp_db);
    json_int(&w, "family", v->eq.family);
    json_int(&w, "view", v->eq.view);
    json_bool(&w, "preamp_auto", v->eq.preamp_auto);
    json_num(&w, "preamp_db", v->eq.preamp_db);
    json_bool(&w, "dirty", v->eq.dirty);
    json_int(&w, "band_count", v->eq.band_count);
    json_obj_close(&w);

    json_obj_open(&w, "display");
    json_bool(&w, "present", v->display.present);
    json_obj_open(&w, "config");
    json_int(&w, "hw_accel", v->display.config.hw_accel);
    json_int(&w, "home", v->display.config.home);
    json_int(&w, "browser", v->display.config.browser);
    json_int(&w, "playlist", v->display.config.playlist);
    json_int(&w, "settings", v->display.config.settings);
    json_int(&w, "visualizer", v->display.config.visualizer);
    json_obj_close(&w);
    json_obj_close(&w);

    json_obj_open(&w, "settings");
    json_bool(&w, "present", v->settings.present);
    json_int(&w, "count", v->settings.count);
    json_obj_close(&w);

    MfErrorInfo err;
    mf_last_error(mf, &err);
    json_obj_open(&w, "last_error");
    json_str(&w, "code", mf_error_name(err.code));
    json_str(&w, "message", err.message);
    json_obj_close(&w);
    json_obj_close(&w);

    const char *doc = json_done(&w);
    if (!doc) {
        fprintf(stderr, "musicos-ctl: status document overflow\n");
        free(buf);
        return 1;
    }
    printf("%s\n", doc);
    free(buf);
    return 0;
}
