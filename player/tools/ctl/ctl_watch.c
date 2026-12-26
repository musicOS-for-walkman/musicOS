/* app/ctl_watch.c - `musicos-ctl --watch`: the typed MfEvent stream.
 *
 * Every line is one MfEvent, printed from inside mf_tick() (ADR-0100 D2: the
 * event and its strings are borrowed for the callback frame only).  This is
 * the observable proof that a non-LVGL client can consume the SDK.
 */
#include "ctl_watch.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <poll.h>

#include "ctl_names.h"

static int g_watch_events;
static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ---- --watch: typed event stream -------------------------------------- */

static void print_kv_str(const char *key, const char *val) {
    printf(" %s=\"", key);
    for (const unsigned char *p = (const unsigned char *)(val ? val : ""); *p; p++)
        putchar(*p < 0x20 || *p == '"' ? ' ' : (int)*p);
    putchar('"');
}

void ctl_watch_on_event(void *ctx, const MfEvent *ev) {
    (void)ctx;
    g_watch_events++;
    switch (ev->kind) {
    case MF_EV_VIEW_COMMITTED:
        printf("view.committed seq=%u dirty=0x%08x\n", ev->seq,
               ev->u.view_committed.dirty);
        break;
    case MF_EV_SYNC_STATE:
        printf("sync.state seq=%u state=%s reason=%d\n", ev->seq,
               ctl_sync_name(ev->u.sync.state), (int)ev->u.sync.reason);
        break;
    case MF_EV_CONNECTION:
        printf("connection seq=%u connected=%d\n", ev->seq,
               ev->u.connection.connected);
        break;
    case MF_EV_PLAYBACK_STATE:
        printf("playback.state seq=%u playing=%d mode=%s song=%d "
               "position_ms=%lld duration_ms=%lld",
               ev->seq, ev->u.playback.playback.playing,
               ctl_mode_name(ev->u.playback.playback.mode),
               ev->u.playback.playback.song,
               (long long)ev->u.playback.playback.position_ms,
               (long long)ev->u.playback.playback.duration_ms);
        print_kv_str("title", ev->u.playback.playback.title);
        print_kv_str("artist", ev->u.playback.playback.artist);
        putchar('\n');
        break;
    case MF_EV_POSITION:
        printf("playback.position seq=%u position_ms=%lld duration_ms=%lld\n",
               ev->seq, (long long)ev->u.position.position_ms,
               (long long)ev->u.position.duration_ms);
        break;
    case MF_EV_QUEUE_CHANGED:
        printf("queue.changed seq=%u count=%d pos=%d epoch=%llu",
               ev->seq, ev->u.queue.queue.count, ev->u.queue.queue.pos,
               (unsigned long long)ev->u.queue.queue.epoch);
        print_kv_str("label", ev->u.queue.queue.label);
        putchar('\n');
        break;
    case MF_EV_VOLUME_CHANGED:
        printf("volume.changed seq=%u value=%d source=%s\n", ev->seq,
               ev->u.volume.value, ctl_volume_source_name(ev->u.volume.source));
        break;
    case MF_EV_POWER_STATE:
        printf("power.state seq=%u state=%s backlight=%d battery=%d "
               "charging=%d screen_on=%d\n",
               ev->seq, ev->u.power.power.state, ev->u.power.power.backlight,
               ev->u.power.power.battery_capacity,
               ev->u.power.power.charging, ev->u.power.power.screen_on);
        break;
    case MF_EV_SCREEN_TRANSITION:
        printf("screen.transition seq=%u on=%d ack_id=%u timeout_ms=%d",
               ev->seq, ev->u.screen.on, ev->u.screen.ack_id,
               ev->u.screen.timeout_ms);
        print_kv_str("name", ev->u.screen.name);
        putchar('\n');
        break;
    case MF_EV_SUSPEND_RESUME:
        printf("suspend.resume seq=%u ack_id=%u", ev->seq,
               ev->u.suspend.ack_id);
        print_kv_str("name", ev->u.suspend.name);
        putchar('\n');
        break;
    case MF_EV_SCREEN_APPLIED:
        printf("screen.applied seq=%u acked=%d ack_id=%u", ev->seq,
               ev->u.screen_applied.acked, ev->u.screen_applied.ack_id);
        print_kv_str("event", ev->u.screen_applied.event);
        putchar('\n');
        break;
    case MF_EV_POWER_DIALOG:
        printf("power.dialog seq=%u open=%d\n", ev->seq,
               ev->u.dialog.open);
        break;
    case MF_EV_BATTERY:
        printf("battery seq=%u present=%d capacity=%d voltage_mv=%d "
               "charging=%d\n",
               ev->seq, ev->u.battery.present, ev->u.battery.capacity,
               ev->u.battery.voltage_mv, ev->u.battery.charging);
        break;
    case MF_EV_TOAST:
        printf("toast seq=%u level=%d", ev->seq, ev->u.toast.level);
        print_kv_str("text", ev->u.toast.text);
        putchar('\n');
        break;
    case MF_EV_OP_RESULT:
        printf("op.result seq=%u op_id=%llu state=%s error=%s\n", ev->seq,
               (unsigned long long)ev->u.op_result.op_id,
               ctl_op_state_name(ev->u.op_result.state),
               ev->u.op_result.error_name);
        break;
    case MF_EV_LIBRARY_CHANGED:
        printf("library.changed seq=%u tracks=%lld visible=%lld scanning=%d\n",
               ev->seq, (long long)ev->u.library.library.tracks,
               (long long)ev->u.library.library.visible,
               ev->u.library.library.scanning);
        break;
    case MF_EV_POWER_WAKE:
        printf("power.wake seq=%u resume=%d\n", ev->seq,
               ev->u.wake.resume);
        break;
    case MF_EV_OP_FINISHED:
        printf("op.finished seq=%u ok=%d", ev->seq,
               ev->u.op_finished.ok);
        print_kv_str("op_id", ev->u.op_finished.op_id);
        putchar('\n');
        break;
    case MF_EV_ARTWORK_READY:
        printf("artwork.ready seq=%u ready=%d side=%d width=%d height=%d",
               ev->seq, ev->u.artwork.ready, ev->u.artwork.side,
               ev->u.artwork.width, ev->u.artwork.height);
        print_kv_str("path", ev->u.artwork.path);
        putchar('\n');
        break;
    case MF_EV_ROUTE_CHANGED:
        printf("route.changed seq=%u", ev->seq);
        print_kv_str("pcm", ev->u.route.route.pcm);
        printf(" headphone=%d external=%d mix_local=%d mix_external=%d\n",
               ev->u.route.route.headphone, ev->u.route.route.external,
               ev->u.route.route.mix_local, ev->u.route.route.mix_external);
        break;
    case MF_EV_BT_CHANGED:
        printf("bt.changed seq=%u state=%s powered=%d\n", ev->seq,
               ev->u.bt.bt.state, ev->u.bt.bt.powered);
        break;
    case MF_EV_EXT_STATUS:
        printf("ext.status seq=%u domain=%s dirty=0x%08x\n", ev->seq,
               ctl_ext_domain_name(ev->u.ext.domain), ev->u.ext.dirty);
        break;
    case MF_EV_WEB_CONFIRM:
        printf("web.confirm seq=%u ttl_s=%d", ev->seq, ev->u.web_confirm.ttl_s);
        print_kv_str("confirm_id", ev->u.web_confirm.confirm_id);
        print_kv_str("kind", ev->u.web_confirm.kind);
        print_kv_str("name", ev->u.web_confirm.name);
        print_kv_str("scopes", ev->u.web_confirm.scopes);
        print_kv_str("code", ev->u.web_confirm.code);
        putchar('\n');
        break;
    default:
        printf("event seq=%u kind=%d\n", ev->seq, (int)ev->kind);
        break;
    }
    fflush(stdout);
}

static void watch_loop(MfClient *mf, int duration_ms);

int ctl_watch_run(MfClient *mf, int watch_ms) {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    watch_loop(mf, watch_ms);
    if (getenv("MUSICOS_CTL_QUIET") == NULL)
        fprintf(stderr, "musicos-ctl: %d event(s)\n", g_watch_events);
    return 0;
}

static void watch_loop(MfClient *mf, int duration_ms) {
    uint64_t start = now_ms();
    for (;;) {
        if (g_stop) break;
        int wait = 50;
        if (duration_ms >= 0) {
            uint64_t elapsed = now_ms() - start;
            if (elapsed >= (uint64_t)duration_ms) break;
            if ((uint64_t)wait > (uint64_t)duration_ms - elapsed)
                wait = (int)((uint64_t)duration_ms - elapsed);
        }
        int fd = mf_poll_fd(mf);
        if (fd >= 0) {
            struct pollfd pf;
            pf.fd = fd;
            pf.events = POLLIN;
            pf.revents = 0;
            poll(&pf, 1, wait);
        } else {
            struct timespec ts = { 0, 10 * 1000 * 1000L };
            nanosleep(&ts, NULL);
        }
        mf_tick(mf);
    }
}
