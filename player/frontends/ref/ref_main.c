/* ref_main.c - musicos-ui-ref, the ADR-0100 Phase 2b reference frontend.
 *
 * A complete, replaceable frontend in ~one file:
 *   - links only libmusicos_frontend.a + libmusicos_wire.a (plus the shared
 *     `present` platform layer and the libc-ish log helper on the desktop);
 *   - includes zero compat_shim/ and zero player/ui/ headers;
 *   - paints a BGRA framebuffer with the boot UI's bitmap font, so it proves
 *     the SDK is independent of LVGL as well;
 *   - answers the real panel handshake (present_panel_off/on + mf_ack_screen)
 *     instead of letting the SDK fake it.
 *
 * MVP scope (ADR-0100 Phase 2b): cold-start handshake, status bar + now-playing
 * summary, one paginated library list with tap-to-play, and the
 * power.screen_off / power.wake / power.suspend_resume handshakes.
 *
 *   musicos-ui-ref [--socket PATH] [--frames N] [--dump PATH]
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "musicos_frontend/mf.h"
#include "musicos_platform/input.h"
#include "musicos_platform/present.h"

#include "ref_ui.h"

#ifndef MUSICOS_PANEL_H
#define MUSICOS_PANEL_H 800
#endif

static MfClient *g_mf;
static int g_present_ready;   /* present_init() has run: events may draw */
static int g_screen_off;      /* the daemon asked us to blank the panel */
static int g_swallow_tap;     /* this tap only woke the panel */
static int g_dirty = 1;
/* Set from the SIGTERM/SIGINT handler only: the main loop then exits through
 * the normal cleanup path (ref_input_close() releases EVIOCGRAB and mf_close()
 * closes the socket, so the daemon frees the primary slot immediately instead
 * of waiting for the launcher's SIGKILL deadline). */
static volatile sig_atomic_t g_quit;
static RefUiState g_ui;
static RefLayout g_layout;

static void on_signal(int sig) {
    (void)sig;
    g_quit = 1;
}

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000u);
}

/* A typed event arrived: mark the frame dirty, and answer the two handshakes
 * the daemon owns.  The SDK never acks on our behalf (ADR-0100 non-goal 5). */
static void on_mf_event(void *ctx, const MfEvent *ev) {
    (void)ctx;
    if (!g_present_ready) {
        g_dirty = 1;
        return;
    }
    switch (ev->kind) {
    case MF_EV_VIEW_COMMITTED:
    case MF_EV_SYNC_STATE:
    case MF_EV_CONNECTION:
    case MF_EV_PLAYBACK_STATE:
    case MF_EV_POSITION:
    case MF_EV_QUEUE_CHANGED:
    case MF_EV_VOLUME_CHANGED:
    case MF_EV_POWER_STATE:
    case MF_EV_BATTERY:
    case MF_EV_LIBRARY_CHANGED:
    case MF_EV_EXT_STATUS:
    case MF_EV_ROUTE_CHANGED:
    case MF_EV_BT_CHANGED:
        g_dirty = 1;
        break;
    case MF_EV_SCREEN_TRANSITION: {
        int rc = 0;
        if (ev->u.screen.on) {
            if (!ev->u.screen.resume) {
                rc = present_panel_on();
                g_screen_off = 0;
                g_swallow_tap = 0;
            }
            /* resume=1: the EGL context did not survive mem.  Keep the draw
             * gate closed and let MF_EV_SUSPEND_RESUME rebuild the presenter
             * before the first post-resume frame (same contract as the LVGL
             * shell).  The SDK still acks this transition; it is only the
             * drawing that waits. */
        } else {
            rc = present_panel_off();
            g_screen_off = 1;
        }
        g_dirty = 1;
        fprintf(stderr, "ref: %s panel=%s resume=%d rc=%d\n", ev->u.screen.name,
                ev->u.screen.on ? "on" : "off", ev->u.screen.resume ? 1 : 0,
                rc);
        if (rc == 0 && ev->u.screen.ack_id)
            (void)mf_ack_screen(g_mf, ev->u.screen.name, ev->u.screen.ack_id);
        break;
    }
    case MF_EV_POWER_WAKE:
        if (!ev->u.wake.resume) {
            (void)present_panel_on();
            g_screen_off = 0;
            g_swallow_tap = 0;
            g_dirty = 1;
            fprintf(stderr, "ref: power.wake\n");
        }
        break;
    case MF_EV_SUSPEND_RESUME: {
        int rc = present_reinit();
        fprintf(stderr, "ref: suspend_resume reinit=%d\n", rc);
        if (rc == 0) {
            /* The presenter is valid again: this is the mem-resume completion
             * point, so the draw gate opens here and nowhere earlier. */
            g_screen_off = 0;
            g_swallow_tap = 0;
            g_dirty = 1;
            if (ev->u.suspend.ack_id)
                (void)mf_ack_suspend_resume(g_mf, ev->u.suspend.ack_id);
        }
        break;
    }
    case MF_EV_SCREEN_APPLIED:
        /* Visible in the launcher log: how the hot-switch test proves the
         * panel handshake really completed. */
        printf("ref: screen applied event=%s ack_id=%u acked=%d\n",
               ev->u.screen_applied.event, ev->u.screen_applied.ack_id,
               ev->u.screen_applied.acked ? 1 : 0);
        fflush(stdout);
        g_dirty = 1;
        break;
    case MF_EV_TOAST:
        ref_ui_toast(&g_ui, ev->u.toast.text, now_ms(), 2500);
        g_dirty = 1;
        break;
    case MF_EV_OP_RESULT:
        if (ev->u.op_result.state == MF_OP_REJECTED ||
            ev->u.op_result.state == MF_OP_STALE ||
            ev->u.op_result.state == MF_OP_OUTCOME_UNKNOWN) {
            char msg[MF_MAX_MESSAGE + 32];
            snprintf(msg, sizeof(msg), "op failed: %s",
                     ev->u.op_result.error_name[0]
                         ? ev->u.op_result.error_name
                         : mf_error_name(MF_ERR_IO));
            ref_ui_toast(&g_ui, msg, now_ms(), 2500);
            g_dirty = 1;
        }
        break;
    default:
        break;
    }
}

static void toast_error(const char *what, MfError err) {
    if (err == MF_OK) return;
    char msg[96];
    snprintf(msg, sizeof(msg), "%s: %s", what, mf_error_name(err));
    ref_ui_toast(&g_ui, msg, now_ms(), 2500);
    g_dirty = 1;
}

/* Queue the current page (the rows the user is looking at) and start at the
 * tapped row.  This is the SDK's identity-safe path: it never passes a raw
 * library index to the daemon. */
static void play_page_row(int index) {
    int64_t first = (int64_t)g_ui.page * (int64_t)g_layout.rows;
    MfQueueItem items[32];
    int count = 0, start = -1;
    for (int i = 0; i < g_layout.rows && count < 32; i++) {
        int64_t idx = first + i;
        MfTrackInfo probe;
        if (!mf_lib_track_at(g_mf, (int)idx, &probe)) break;
        if (idx == (int64_t)index) start = count;
        MfQueueItem *it = &items[count];
        memset(it, 0, sizeof(*it));
        if (!mf_lib_make_queue_item(g_mf, (int)idx, it)) break;
        count++;
    }
    if (count == 0 || start < 0) {
        ref_ui_toast(&g_ui, "track is no longer available", now_ms(), 2500);
        g_dirty = 1;
        return;
    }
    MfCommitPoint cp = mf_commit_point(g_mf);
    MfOpId op = 0;
    MfError err = mf_cmd_queue_set(g_mf, &cp, items, count, start, "ref", &op);
    toast_error("play", err);
}

static void handle_input(void) {
    MpInputEvent ev;
    while (mp_input_poll(&ev)) {
        switch (ev.kind) {
        case MP_IN_PRESS: {
            /* Report the touch so the daemon's idle timer sees the user; a
             * press on a dark panel only wakes it. */
            if (g_screen_off) g_swallow_tap = 1;
            MfOpId op = 0;
            (void)mf_power_poke(g_mf, &op);
            break;
        }
        case MP_IN_RELEASE: {
            if (g_swallow_tap) {
                g_swallow_tap = 0;
                break;
            }
            int index = -1;
            RefUiAction act = ref_ui_tap(&g_ui, g_mf, &g_layout, ev.x, ev.y,
                                         &index);
            MfOpId op = 0;
            switch (act) {
            case REF_ACT_TOGGLE:
                toast_error("playback", mf_cmd_toggle(g_mf, &op));
                break;
            case REF_ACT_PREV_PAGE:
            case REF_ACT_NEXT_PAGE:
                g_dirty = 1;
                break;
            case REF_ACT_PLAY_ROW:
                play_page_row(index);
                break;
            default:
                break;
            }
            break;
        }
        case MP_IN_KEY: {
            MfOpId op = 0;
            switch (ev.keycode) {
            case 164: toast_error("playback", mf_cmd_toggle(g_mf, &op)); break;
            case 163: toast_error("next", mf_cmd_next(g_mf, &op)); break;
            case 165: toast_error("prev", mf_cmd_prev(g_mf, &op)); break;
            case 115:
                toast_error("volume", mf_cmd_step_volume(g_mf, 1, &op));
                break;
            case 114:
                toast_error("volume", mf_cmd_step_volume(g_mf, -1, &op));
                break;
            default: break;
            }
            break;
        }
        case MP_IN_QUIT:
            g_quit = 1;
            break;
        default:
            break;
        }
    }
}

static int write_dump(const char *path, const uint32_t *fb, size_t bytes) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        fprintf(stderr, "ref: open %s: %s\n", path, strerror(errno));
        return -1;
    }
    size_t off = 0;
    while (off < bytes) {
        ssize_t n = write(fd, (const char *)fb + off, bytes - off);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)n;
    }
    close(fd);
    printf("ref: dumped %s (%zu bytes)\n", path, bytes);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    const char *sock = NULL;
    const char *dump = NULL;
    uint32_t frames = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--socket") && i + 1 < argc) sock = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: musicos-ui-ref [--socket PATH] [--frames N] "
                   "[--dump PATH]\n");
            return 0;
        } else {
            fprintf(stderr, "ref: unknown argument %s\n", argv[i]);
            return 2;
        }
    }

    char def[256];
    if (!sock) {
        mf_default_sock_path(def, sizeof(def));
        sock = def;
    }

    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "musicos-ui-ref";
    cfg.role = MF_ROLE_PRIMARY;
    cfg.on_event = on_mf_event;
    cfg.auto_reconnect = true;

    /* The launcher kills the old frontend and immediately starts this one: the
     * daemon may still count the dead connection as the primary for a moment.
     * Retry the handshake briefly instead of exiting and being counted as a
     * crash. */
    MfErrorInfo err;
    memset(&err, 0, sizeof(err));
    for (int attempt = 0; attempt < 50 && !g_mf; attempt++) {
        cfg.transport = mf_transport_unix(sock);
        if (!cfg.transport.ctx) {
            err.code = MF_ERR_IO;
            snprintf(err.message, sizeof(err.message), "connect: %s",
                     strerror(errno));
        } else {
            g_mf = mf_open(&cfg, &err);
        }
        if (g_mf) break;
        if (err.code != MF_ERR_ROLE_TAKEN && err.code != MF_ERR_IO) break;
        struct timespec ts = { 0, 100 * 1000000L };
        nanosleep(&ts, NULL);
    }
    if (!g_mf) {
        fprintf(stderr, "ref: frontend SDK: %s (%s)\n",
                mf_error_name(err.code), err.message);
        return 1;
    }

    ref_ui_layout(&g_layout, REF_PANEL_W, MUSICOS_PANEL_H);
    ref_ui_init(&g_ui);

    if (present_init(g_layout.w, g_layout.h) != 0) {
        fprintf(stderr, "ref: present_init failed\n");
        mf_close(g_mf);
        return 1;
    }
    g_present_ready = 1;
    if (mp_input_init(g_layout.w, g_layout.h) != 0)
        fprintf(stderr, "ref: no touch device, keyboard/SDL input only\n");

    /* Installed after present_init(): SDL3 replaces SIGINT/SIGTERM with its
     * own quit-event handlers during SDL_InitSubSystem(SDL_INIT_VIDEO), so an
     * earlier sigaction would be overwritten on the desktop.  A clean exit
     * lets mf_close() release the primary slot before the launcher's SIGKILL
     * deadline; window-close still arrives as SDL_EVENT_QUIT. */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)sigaction(SIGINT, &sa, NULL);

    size_t fb_bytes = (size_t)g_layout.w * (size_t)g_layout.h * 4u;
    uint32_t *fb = (uint32_t *)calloc(1, fb_bytes);
    if (!fb) {
        fprintf(stderr, "ref: out of memory\n");
        mp_input_close();
        present_close();
        mf_close(g_mf);
        return 1;
    }

    printf("ref: connected %s (%dx%d, %lld track(s))\n", sock, g_layout.w,
           g_layout.h, (long long)mf_lib_track_count(g_mf));
    fflush(stdout);

    uint32_t last_draw = 0;
    uint32_t drawn = 0;
    int dumped = 0;
    while (!g_quit) {
        (void)mf_tick(g_mf);
        handle_input();

        uint32_t now = now_ms();
        int need = g_dirty || now - last_draw >= 100u;
        if (!g_screen_off && need) {
            ref_ui_draw(&g_ui, g_mf, &g_layout, fb, now);
            present_upload_rect_bgra(fb, 0, 0, g_layout.w, g_layout.h);
            present_commit();
            last_draw = now;
            g_dirty = 0;
            drawn++;
            if (dump && !dumped) {
                dumped = 1;
                (void)write_dump(dump, fb, fb_bytes);
                break;
            }
        }
        if (frames && drawn >= frames) break;

        int mfd = mf_poll_fd(g_mf);
        int tfd = mp_input_fd();
        struct pollfd pf[2];
        nfds_t nfds = 0;
        if (mfd >= 0) {
            pf[nfds].fd = mfd;
            pf[nfds].events = POLLIN;
            pf[nfds].revents = 0;
            nfds++;
        }
        if (tfd >= 0) {
            pf[nfds].fd = tfd;
            pf[nfds].events = POLLIN;
            pf[nfds].revents = 0;
            nfds++;
        }
        if (nfds > 0) (void)poll(pf, nfds, g_screen_off ? 200 : 16);
        else {
            struct timespec ts = { 0, (g_screen_off ? 200 : 16) * 1000000L };
            nanosleep(&ts, NULL);
        }
    }

    printf("ref: rendered %u frame(s), song=%d playing=%d vol=%d\n", drawn,
           mf_view(g_mf)->playback.song,
           mf_view(g_mf)->playback.playing ? 1 : 0, mf_view(g_mf)->volume.value);
    fflush(stdout);
    mp_input_close();
    free(fb);
    present_close();
    mf_close(g_mf);
    return 0;
}
