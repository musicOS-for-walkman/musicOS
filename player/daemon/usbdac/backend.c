/* Device build only: the desktop uses usbdac_stub.c. */
#define _GNU_SOURCE
#ifndef MUSICOS_HOST
#include "daemon/usbdac/uac_state.h"
#include "daemon/audio/audio.h"
#include "shared/fsutil.h"
#include "daemon/storage/storage.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef MUSICOS_HOST
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <linux/netlink.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif


/* The module's single state object.  Every file in this module works on it;
 * the mutex protects the fields the LVGL thread reads (st, active, ...). */
Backend g = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .wake = { -1, -1 },
    .netlink = -1,
    .buffer_ms = UAC_BUFFER_DEFAULT_MS,
    .mode_lock = -1,
};

static int buffer_conf_loaded;

static void load_buffer_conf(void) {
    if (buffer_conf_loaded) return;
    buffer_conf_loaded = 1;
    char text[256];
    if (fsutil_read_text(UAC_CONF_PATH, text, sizeof(text)) < 0) return;
    char *p = strstr(text, "buffer_ms=");
    if (!p) return;
    int ms = atoi(p + 10);
    if (ms < UAC_BUFFER_MIN_MS) ms = UAC_BUFFER_MIN_MS;
    if (ms > UAC_BUFFER_MAX_MS) ms = UAC_BUFFER_MAX_MS;
    pthread_mutex_lock(&g.mu);
    g.buffer_ms = ms;
    g.st.buffer_ms = ms;
    pthread_mutex_unlock(&g.mu);
}

/* periodic state                                                      */
/* ------------------------------------------------------------------ */

void activation_ready(void) {
    double now = now_s();
    int configured = read_host_configured();
    int speed = configured ? read_usb_speed() : 0;
    int charging = read_charging();
    int card = uac_card_present();

    pthread_mutex_lock(&g.mu);
    g.usb_configured = configured;
    g.usb_speed_cached = speed;
    g.usb_charging = charging;
    g.usb_card_present = card;
    g.active = 1;
    g.host_seen = configured;
    g.connected_t0 = configured ? now : 0;
    g.st.state = USB_DAC_READY;
    g.st.error[0] = 0;
    g.st.host[0] = 0;
    g.st.host_detail[0] = 0;
    if (configured) {
        snprintf(g.st.host, sizeof(g.st.host), "@i18n:UAC_HOST");
        snprintf(g.st.host_detail, sizeof(g.st.host_detail),
                 "USB Audio Class 2.0");
    } else {
        snprintf(g.st.host_detail, sizeof(g.st.host_detail),
                 "@i18n:UAC_WAIT_CONN");
    }
    g.st.usb_speed = speed;
    g.st.charging = charging;
    g.st.uptime_s = 0;
    g.st.rate = 0;
    g.st.bits = 0;
    g.st.channels = 2;
    g.st.data_mb = 0;
    g.st.xrun = 0;
    g.st.level = 0;
    g.st.bytes_per_sec = 0;
    g.st.latency_ms = 0;
    g.st.buffer_ms = g.buffer_ms;
    snprintf(g.st.alt, sizeof(g.st.alt), "@i18n:UAC_ALT_IDLE");
    g.st.endpoint[0] = 0;
    pthread_mutex_unlock(&g.mu);
}

void host_check(void) {
    pthread_mutex_lock(&g.mu);
    int configured = g.usb_configured;
    int card = g.usb_card_present;
    UsbDacState state = g.st.state;
    int seen = g.host_seen;
    pthread_mutex_unlock(&g.mu);

    if (!card && (state == USB_DAC_READY || state == USB_DAC_STREAMING)) {
        close_stream();
        pthread_mutex_lock(&g.mu);
        g.st.state = USB_DAC_DISCONNECTED;
        snprintf(g.st.error, sizeof(g.st.error), "@i18n:UAC_NODE_GONE");
        g.st.host[0] = 0;
        snprintf(g.st.host_detail, sizeof(g.st.host_detail),
                 "@i18n:UAC_WAIT_RECONN");
        g.host_seen = 0;
        g.connected_t0 = 0;
        pthread_mutex_unlock(&g.mu);
        uac_log("UAC card disappeared");
        return;
    }

    if (configured && card) {
        if (!seen) {
            pthread_mutex_lock(&g.mu);
            g.host_seen = 1;
            g.connected_t0 = now_s();
            if (g.st.state == USB_DAC_DISCONNECTED) {
                g.st.state = USB_DAC_READY;
                g.st.error[0] = 0;
            }
            snprintf(g.st.host, sizeof(g.st.host), "@i18n:UAC_HOST");
            snprintf(g.st.host_detail, sizeof(g.st.host_detail),
                     "USB Audio Class 2.0");
            pthread_mutex_unlock(&g.mu);
            uac_log("host connected");
        } else {
            pthread_mutex_lock(&g.mu);
            if (g.st.state == USB_DAC_DISCONNECTED) {
                g.st.state = USB_DAC_READY;
                g.st.error[0] = 0;
                g.connected_t0 = now_s();
            }
            snprintf(g.st.host, sizeof(g.st.host), "@i18n:UAC_HOST");
            snprintf(g.st.host_detail, sizeof(g.st.host_detail),
                     "USB Audio Class 2.0");
            pthread_mutex_unlock(&g.mu);
        }
    } else if (seen && (state == USB_DAC_READY || state == USB_DAC_STREAMING ||
                        state == USB_DAC_ERROR)) {
        close_stream();
        pthread_mutex_lock(&g.mu);
        g.host_seen = 0;
        g.connected_t0 = 0;
        g.st.state = USB_DAC_DISCONNECTED;
        snprintf(g.st.error, sizeof(g.st.error), "@i18n:UAC_HOST_DISC");
        g.st.host[0] = 0;
        snprintf(g.st.host_detail, sizeof(g.st.host_detail),
                 "@i18n:UAC_WAIT_RECONN");
        g.st.usb_speed = 0;
        g.st.uptime_s = 0;
        pthread_mutex_unlock(&g.mu);
        uac_log("host disconnected");
    }
}

void update_stats(void) {
    double now = now_s();

    pthread_mutex_lock(&g.mu);
    g.st.charging = g.usb_charging;
    g.st.usb_speed = g.usb_configured ? g.usb_speed_cached : 0;
    if (g.connected_t0 > 0)
        g.st.uptime_s = (int)(now - g.connected_t0);
    else
        g.st.uptime_s = 0;

    if (g.streaming) {
        if (now - g.last_stats >= 0.5) {
            uint64_t df = g.stream_frames - g.last_frames;
            double dt = now - g.last_stats;
            if (dt > 0)
                g.st.bytes_per_sec = (uint64_t)((double)df *
                    (double)g.channels * (double)(g.host_bits / 8) / dt);
            g.last_frames = g.stream_frames;
            g.last_stats = now;
        }
        g.st.rate = g.rate;
        g.st.bits = g.host_bits;
        g.st.channels = g.channels;
        g.st.latency_ms = g.latency_ms;
        g.st.level = (now - g.last_data > 0.5) ? 0 : g.level;
        g.st.data_mb = (int)(g.session_bytes / 1000000ULL);
        g.st.xrun = g.xrun;
    } else {
        g.st.level = 0;
        g.st.bytes_per_sec = 0;
    }
    pthread_mutex_unlock(&g.mu);
}

/* ------------------------------------------------------------------ */
/* worker                                                              */
/* ------------------------------------------------------------------ */

int do_reconnect(void) {
    uac_log("reconnect requested");
    close_stream();
    netlink_close();

    pthread_mutex_lock(&g.mu);
    g.st.state = USB_DAC_CONNECTING;
    g.st.error[0] = 0;
    g.st.level = 0;
    g.st.bytes_per_sec = 0;
    pthread_mutex_unlock(&g.mu);

    if (usb_switch_uac() != 0) return 0;
    int rc = wait_uac_card(8000);
    if (rc == -2) return -1;
    if (rc != 0) {
        uac_log("reconnect: card did not appear");
        return 0;
    }
    int fd = netlink_open();
    if (fd < 0) return 0;
    g.netlink = fd;
    ensure_adbd();
    activation_ready();
    uac_log("reconnect ready");
    return 1;
}

int take_reopen(void) {
    pthread_mutex_lock(&g.mu);
    int r = g.reopen_req;
    g.reopen_req = 0;
    pthread_mutex_unlock(&g.mu);
    return r;
}

int poll_once(void) {
    struct pollfd pfds[2];
    int nfds = 0;
    pfds[nfds].fd = g.wake[0];
    pfds[nfds].events = POLLIN;
    pfds[nfds].revents = 0;
    nfds++;
    int nl_index = -1;
    if (g.netlink >= 0) {
        nl_index = nfds;
        pfds[nfds].fd = g.netlink;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }

    int timeout = 250;
    if (g.streaming) {
        pthread_mutex_lock(&g.mu);
        int bms = g.buffer_ms;
        pthread_mutex_unlock(&g.mu);
        timeout = bms <= 5 ? 1 : (bms <= 30 ? 2 : 5);
    }
    int pr = poll(pfds, (nfds_t)nfds, timeout);
    if (pr < 0 && errno != EINTR) {
        uac_log("poll: %s", strerror(errno));
        return -1;
    }
    if (pr > 0 && (pfds[0].revents & POLLIN)) {
        char b[64];
        while (read(g.wake[0], b, sizeof(b)) > 0) { }
    }
    if (pr > 0 && nl_index >= 0 && (pfds[nl_index].revents & POLLIN))
        netlink_drain();

    if (g.streaming) route_check();
    if (g.streaming) {
        if (pump_stream() < 0) {
            /* stream_error() already published the reason; stay active so the
             * UI can retry with the gadget still enumerated. */
        }
    }

    double now = now_s();
    if (now >= g.next_periodic) {
        host_check();
        update_stats();
        g.next_periodic = now + 0.5;
    }
    return 0;
}

static void *worker_main(void *arg) {
    (void)arg;
    char failmsg[96] = "";
    int failed = 0;

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 10;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0)
        uac_log("worker RT priority 10");
    else
        uac_log("worker RT priority failed: %s", strerror(errno));
    uac_log("worker start");
    unlink(UAC_MARKER);
    unlink(UAC_HEARTBEAT);
    if (write_runtime_text(UAC_MARKER, "1\n") != 0)
        uac_log("write active marker failed: %s", strerror(errno));
    if (guard_heartbeat_start() != 0) {
        snprintf(failmsg, sizeof(failmsg), "@i18n:UAC_HB_ERR");
        failed = 1;
        goto done;
    }

    if (stop_requested()) goto done;
    if (usb_switch_uac() != 0) {
        snprintf(failmsg, sizeof(failmsg), "@i18n:UAC_GADGET_ERR");
        failed = 1;
        goto done;
    }
    int rc = wait_uac_card(8000);
    if (rc == -2) {
        uac_log("switch cancelled");
        goto done;
    }
    if (rc != 0) {
        snprintf(failmsg, sizeof(failmsg), "@i18n:UAC_NO_CARD|%d", UAC_CARD);
        failed = 1;
        goto done;
    }
    int fd = netlink_open();
    if (fd < 0) {
        snprintf(failmsg, sizeof(failmsg), "@i18n:UAC_NL_ERR");
        failed = 1;
        goto done;
    }
    g.netlink = fd;
    ensure_adbd();
    activation_ready();
    g.next_periodic = 0;
    uac_log("ready card=%d netlink=%d", UAC_CARD, fd);

    while (!stop_requested()) {
        if (take_reopen()) {
            int rrate = g.rate, rbits = g.host_bits;
            uac_log("buffer change: reopen rate=%d buffer=%dms", rrate, g.buffer_ms);
            close_stream();
            enter_stream(rrate, rbits);
            continue;
        }
        int rr = take_reconnect();
        if (rr) {
            int r = do_reconnect();
            if (r < 0) break;
            if (r == 0) {
                snprintf(failmsg, sizeof(failmsg), "@i18n:UAC_RECONN_ERR");
                failed = 1;
                break;
            }
            continue;
        }
        if (poll_once() < 0) {
            snprintf(failmsg, sizeof(failmsg), "@i18n:UAC_POLL_ERR");
            failed = 1;
            break;
        }
    }

done:
    guard_heartbeat_stop();
    close_stream();
    netlink_close();
    /* Keep the marker/heartbeat until adb is back: if the process dies during
     * restore, the guard notices the missing heartbeat and restores adb. */
    int restored = usb_restore_adb();
    if (restored == 0) {
        guard_stop();
        guard_reap();
    } else {
        uac_log("adb restore failed, leaving guard armed");
    }

    pthread_mutex_lock(&g.mu);
    g.active = 0;
    g.worker = 0;
    g.streaming = 0;
    int mode_lock = g.mode_lock;
    g.mode_lock = -1;
    g.st.level = 0;
    g.st.bytes_per_sec = 0;
    if (failed) {
        g.st.state = USB_DAC_ERROR;
        snprintf(g.st.error, sizeof(g.st.error), "%s",
                 failmsg[0] ? failmsg : "@i18n:UAC_START_ERR");
    } else {
        g.st.state = USB_DAC_OFF;
        g.st.error[0] = 0;
    }
    pthread_mutex_unlock(&g.mu);
    usb_mode_lock_release(mode_lock);

    uac_log("worker exit failed=%d msg=%s", failed, failmsg);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

int usbdac_backend_available(void) {
    return path_exists(USB_DIR) && path_exists("/dev/snd");
}

int usbdac_backend_activate(void) {
    load_buffer_conf();
    pthread_mutex_lock(&g.mu);
    if (g.worker) {
        int ret = 0;
        if (g.st.state == USB_DAC_ERROR) {
            g.st.state = USB_DAC_CONNECTING;
            g.st.error[0] = 0;
            g.reconnect = 1;
            wake_worker();
            ret = 1;
        }
        pthread_mutex_unlock(&g.mu);
        return ret;
    }

    /* The previous worker already cleared g.worker but its joinable pthread
     * handle is still live.  Join it before overwriting g.tid; otherwise
     * repeated enter/leave cycles leak one thread stack each time. */
    if (g.thread_started) {
        pthread_join(g.tid, NULL);
        g.thread_started = 0;
    }

    int mode_lock = usb_mode_lock_acquire("usbdac");
    if (mode_lock < 0) {
        g.st.state = USB_DAC_ERROR;
        snprintf(g.st.error, sizeof(g.st.error), "@i18n:UAC_USB_BUSY");
        pthread_mutex_unlock(&g.mu);
        return -1;
    }
    g.mode_lock = mode_lock;

    memset(&g.st, 0, sizeof(g.st));
    g.st.state = USB_DAC_CONNECTING;
    g.active = 0;
    g.stop = 0;
    g.reconnect = 0;
    g.worker = 1;
    g.level = 0;
    g.xrun = 0;
    g.session_bytes = 0;
    pthread_mutex_unlock(&g.mu);

    if (g.wake[0] < 0) {
        int p[2];
        if (pipe2(p, O_CLOEXEC | O_NONBLOCK) == 0) {
            g.wake[0] = p[0];
            g.wake[1] = p[1];
        } else {
            uac_log("pipe2: %s", strerror(errno));
        }
    }

    if (pthread_create(&g.tid, NULL, worker_main, NULL) != 0) {
        pthread_mutex_lock(&g.mu);
        g.worker = 0;
        g.st.state = USB_DAC_ERROR;
        snprintf(g.st.error, sizeof(g.st.error), "@i18n:UAC_THREAD_ERR");
        int lk = g.mode_lock;
        g.mode_lock = -1;
        pthread_mutex_unlock(&g.mu);
        usb_mode_lock_release(lk);
        return -1;
    }
    g.thread_started = 1;
    uac_log("activate requested");
    return 1;
}

int usbdac_backend_deactivate(void) {
    pthread_mutex_lock(&g.mu);
    if (!g.worker && !g.active) {
        g.st.state = USB_DAC_OFF;
        g.st.error[0] = 0;
        pthread_mutex_unlock(&g.mu);
        return 0;
    }
    g.stop = 1;
    wake_worker();
    pthread_mutex_unlock(&g.mu);
    uac_log("deactivate requested");
    return 1;
}

int usbdac_backend_idle(void) {
    pthread_mutex_lock(&g.mu);
    int idle = !g.worker && !g.active && !g.streaming;
    pthread_mutex_unlock(&g.mu);
    return idle;
}

int usbdac_backend_wait_stopped(int timeout_ms) {
    if (timeout_ms <= 0) timeout_ms = 1500;
    for (int waited = 0; waited < timeout_ms; waited += 10) {
        pthread_mutex_lock(&g.mu);
        int busy = g.worker || g.active || g.streaming;
        pthread_mutex_unlock(&g.mu);
        if (!busy) return 0;
        usleep(10000);
    }
    return -1;
}

int usbdac_backend_reconnect(void) {
    pthread_mutex_lock(&g.mu);
    if (g.worker) {
        g.st.state = USB_DAC_CONNECTING;
        g.st.error[0] = 0;
        g.reconnect = 1;
        wake_worker();
        pthread_mutex_unlock(&g.mu);
        uac_log("reconnect requested");
        return 1;
    }
    pthread_mutex_unlock(&g.mu);
    return usbdac_backend_activate();
}

void usbdac_backend_get_status(UsbDacStatus *out) {
    if (!out) return;
    pthread_mutex_lock(&g.mu);
    *out = g.st;
    if (g.connected_t0 > 0 && out->state != USB_DAC_DISCONNECTED)
        out->uptime_s = (int)(now_s() - g.connected_t0);
    else
        out->uptime_s = 0;
    pthread_mutex_unlock(&g.mu);
}

int usbdac_backend_set_buffer_ms(int ms) {
    load_buffer_conf();
    if (ms < UAC_BUFFER_MIN_MS) ms = UAC_BUFFER_MIN_MS;
    if (ms > UAC_BUFFER_MAX_MS) ms = UAC_BUFFER_MAX_MS;
    pthread_mutex_lock(&g.mu);
    g.buffer_ms = ms;
    g.st.buffer_ms = ms;
    g.st.latency_ms = 0;
    if (g.streaming) g.reopen_req = 1;
    pthread_mutex_unlock(&g.mu);
    wake_worker();
    if (fsutil_write_atomic_fmt(UAC_CONF_PATH, "buffer_ms=%d\n", ms) != 0)
        uac_log("buffer config write failed");
    uac_log("buffer set %dms", ms);
    return ms;
}

int usbdac_backend_get_buffer_ms(void) {
    load_buffer_conf();
    pthread_mutex_lock(&g.mu);
    int ms = g.buffer_ms;
    pthread_mutex_unlock(&g.mu);
    return ms;
}

int usbdac_backend_read_scope(int32_t *dst, int max_frames,
                              int *rate, int *channels) {
    if (!dst || max_frames <= 0) return 0;
    pthread_mutex_lock(&g.mu);
    int n = g.scope_count;
    if (n > max_frames) n = max_frames;
    int start = (g.scope_w - n + UAC_SCOPE_FRAMES) % UAC_SCOPE_FRAMES;
    for (int i = 0; i < n; i++) {
        int idx = (start + i) % UAC_SCOPE_FRAMES;
        dst[i * 2] = g.scope[idx * 2];
        dst[i * 2 + 1] = g.scope[idx * 2 + 1];
    }
    if (rate) *rate = g.scope_rate;
    if (channels) *channels = 2;
    pthread_mutex_unlock(&g.mu);
    return n;
}

void usbdac_backend_shutdown(void) {
    pthread_mutex_lock(&g.mu);
    if (g.worker) {
        g.stop = 1;
        wake_worker();
    }
    pthread_mutex_unlock(&g.mu);

    if (g.thread_started) {
        pthread_join(g.tid, NULL);
        g.thread_started = 0;
    }

    pthread_mutex_lock(&g.mu);
    int still_active = g.active;
    pthread_mutex_unlock(&g.mu);

    if (still_active) {
        if (usb_restore_adb() == 0) {
            guard_stop();
        } else {
            uac_log("shutdown: adb restore failed, leaving guard armed");
        }
        guard_reap();
    }

    /* The worker thread owns the usb-mode lock: it releases the flock on its
     * single exit path (the `done:` label above), which is why this function
     * must join() it first and must NOT release anything itself.  g.mode_lock
     * reads -1 here; releasing that number again could close an unrelated
     * descriptor that reused it. */
    pthread_mutex_lock(&g.mu);
    g.active = 0;
    g.worker = 0;
    g.streaming = 0;
    g.st.state = USB_DAC_OFF;
    g.st.error[0] = 0;
    g.st.level = 0;
    g.st.bytes_per_sec = 0;
    if (g.mode_lock >= 0) {
        /* No worker left to release it: only reachable if a future path sets
         * g.mode_lock without starting a thread. */
        usb_mode_lock_release(g.mode_lock);
        g.mode_lock = -1;
    }
    pthread_mutex_unlock(&g.mu);
}
#endif /* !MUSICOS_HOST */
