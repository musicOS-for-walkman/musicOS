// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_main.c - musicos-ui-classic entry point & daemon event loop.
 *
 * Listening-focused retro Click Wheel frontend built strictly on
 * libmusicos_frontend.a + libmusicos_wire.a + libmusicos_platform.a + FreeType
 * with Mali-450 / desktop GLES2 hardware composition (zero LVGL, zero daemon
 * headers).
 *
 *   musicos-ui-classic [--socket PATH] [--font PATH] [--lang zh_CN|en_US]
 *                      [--theme silver|black]
 *                      [--screen main|nowplaying|albums|songs|settings]
 *                      [--frames N] [--dump PATH]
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

#include "classic_app.h"
#include "classic_art.h"
#include "classic_font.h"
#include "classic_gpu.h"
#define CLASSIC_I18N_IMPL
#include "classic_i18n.h"
#include "classic_library.h"
#include "classic_nav.h"
#include "classic_render.h"
#include "classic_wheel.h"

#ifndef MUSICOS_PANEL_H
#define MUSICOS_PANEL_H 800
#endif

static volatile sig_atomic_t g_quit;
static int g_present_ready;

static void on_signal(int sig) {
    (void)sig;
    g_quit = 1;
}

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000u);
}

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)(ts.tv_nsec / 1000u);
}

void classic_toast(ClassicApp *app, const char *msg, uint32_t now,
                   uint32_t duration_ms) {
    if (!app || !msg) return;
    snprintf(app->toast, sizeof(app->toast), "%.127s", msg);
    app->toast_until_ms = now + duration_ms;
    app->dirty = true;
}

static void init_layout(ClassicLayout *lay, int panel_w, int panel_h) {
    lay->panel_w = panel_w;
    lay->panel_h = panel_h;
    lay->wheel_cx = panel_w / 2;
    int bezel_bot = CLASSIC_BEZEL_Y + CLASSIC_BEZEL_H;
    int avail_h = panel_h - bezel_bot;
    lay->wheel_cy = bezel_bot + avail_h / 2;
    if (avail_h >= 450) {
        lay->wheel_r_out = 186;
        lay->wheel_r_in  = 68;
        lay->center_r    = 66;
    } else {
        lay->wheel_r_out = 172;
        lay->wheel_r_in  = 64;
        lay->center_r    = 62;
    }
}

static void on_mf_event(void *ctx, const MfEvent *ev) {
    ClassicApp *app = (ClassicApp *)ctx;
    if (!app || !g_present_ready) {
        if (app) app->dirty = true;
        return;
    }
    uint32_t now = now_ms();
    switch (ev->kind) {
    case MF_EV_VIEW_COMMITTED:
        if (!classic_i18n_has_override()) {
            const MfView *v = mf_view(app->mf);
            if (v && v->region.present && v->region.locale[0]) {
                ClassicLang prev = classic_i18n_lang();
                if (classic_i18n_set_name(v->region.locale) == 0 &&
                    classic_i18n_lang() != prev)
                    app->cf_card_dirty = true;
            }
        }
        if (app->lib) classic_lib_rebuild(app->lib, app->mf);
        app->dirty = true;
        break;
    case MF_EV_LIBRARY_CHANGED:
        if (app->lib) classic_lib_rebuild(app->lib, app->mf);
        app->dirty = true;
        break;
    case MF_EV_ARTWORK_READY:
        if (app->art && classic_art_on_ready(app->art, &ev->u.artwork)) {
            app->dirty = true;
            app->wheel_dirty = true;
        }
        break;
    case MF_EV_VOLUME_CHANGED:
        if (classic_top(app)->kind == SCR_NOW_PLAYING) {
            if (app->np_mode != NP_BAR_VOLUME)
                app->np_return_mode = app->np_mode;
            app->np_mode = NP_BAR_VOLUME;
            app->np_vol_until_ms = now + 1800u;
        }
        app->dirty = true;
        break;
    case MF_EV_SYNC_STATE:
    case MF_EV_CONNECTION:
    case MF_EV_PLAYBACK_STATE:
    case MF_EV_POSITION:
    case MF_EV_QUEUE_CHANGED:
    case MF_EV_POWER_STATE:
    case MF_EV_BATTERY:
    case MF_EV_EXT_STATUS:
    case MF_EV_ROUTE_CHANGED:
    case MF_EV_BT_CHANGED:
        app->dirty = true;
        break;
    case MF_EV_SCREEN_TRANSITION: {
        int rc = 0;
        if (ev->u.screen.on) {
            if (!ev->u.screen.resume) {
                rc = present_panel_on();
                app->screen_off = false;
                app->swallow_tap = false;
            }
        } else {
            rc = present_panel_off();
            app->screen_off = true;
        }
        app->dirty = true;
        fprintf(stderr, "classic: %s panel=%s resume=%d rc=%d\n",
                ev->u.screen.name, ev->u.screen.on ? "on" : "off",
                ev->u.screen.resume ? 1 : 0, rc);
        if (rc == 0 && ev->u.screen.ack_id)
            (void)mf_ack_screen(app->mf, ev->u.screen.name,
                                ev->u.screen.ack_id);
        break;
    }
    case MF_EV_POWER_WAKE:
        if (!ev->u.wake.resume) {
            (void)present_panel_on();
            app->screen_off = false;
            app->swallow_tap = false;
            app->dirty = true;
        }
        break;
    case MF_EV_SUSPEND_RESUME: {
        int rc = present_reinit();
        fprintf(stderr, "classic: suspend_resume reinit=%d\n", rc);
        if (rc == 0) {
            app->screen_off = false;
            app->swallow_tap = false;
            app->body_dirty = true;
            app->dirty = true;
            if (ev->u.suspend.ack_id)
                (void)mf_ack_suspend_resume(app->mf, ev->u.suspend.ack_id);
        }
        break;
    }
    case MF_EV_SCREEN_APPLIED:
        printf("classic: screen applied event=%s ack_id=%u acked=%d\n",
               ev->u.screen_applied.event, ev->u.screen_applied.ack_id,
               ev->u.screen_applied.acked ? 1 : 0);
        fflush(stdout);
        app->dirty = true;
        break;
    case MF_EV_POWER_DIALOG:
        app->power_dialog_open = ev->u.dialog.open;
        app->power_dialog_sel = 2;
        app->dirty = true;
        break;
    case MF_EV_TOAST:
        classic_toast(app, classic_localize_unknown(ev->u.toast.text), now, 2400u);
        break;
    case MF_EV_OP_RESULT:
        if (ev->u.op_result.state == MF_OP_REJECTED ||
            ev->u.op_result.state == MF_OP_STALE ||
            ev->u.op_result.state == MF_OP_OUTCOME_UNKNOWN) {
            char msg[112];
            snprintf(msg, sizeof(msg), "%s: %s",
                     classic_tr("操作失败", "op failed"),
                     ev->u.op_result.error_name[0]
                         ? ev->u.op_result.error_name
                         : mf_error_name(MF_ERR_IO));
            classic_toast(app, msg, now, 2400u);
        }
        break;
    default:
        break;
    }
}

static void handle_input(ClassicApp *app, ClassicWheel *wheel) {
    MpInputEvent ev;
    uint32_t now = now_ms();
    while (mp_input_poll(&ev)) {
        if (ev.kind == MP_IN_QUIT) {
            g_quit = 1;
            return;
        }
        if (ev.kind == MP_IN_KEY) {
            MfOpId op = 0;
            (void)mf_power_poke(app->mf, &op);
            classic_nav_handle_key(app, ev.keycode, now);
            continue;
        }
        if (ev.kind == MP_IN_PRESS) {
            if (app->screen_off) app->swallow_tap = true;
            MfOpId op = 0;
            (void)mf_power_poke(app->mf, &op);
            if (app->swallow_tap) continue;
        }
        if (app->swallow_tap) {
            if (ev.kind == MP_IN_RELEASE) app->swallow_tap = false;
            continue;
        }

        ClassicWheelAction act;
        classic_wheel_feed(wheel, &app->layout, &ev, &act);

        ClassicWheelZone prev_zone = app->pressed_zone;
        app->pressed_zone = wheel->active ? wheel->down_zone : WHEEL_NONE;
        if (app->pressed_zone != prev_zone) app->wheel_dirty = true;

        if (act.kind == CW_ACT_SCROLL) {
            app->wheel_glow_angle = wheel->glow_angle;
            app->wheel_glow_until_ms = now + 220u;
            app->wheel_dirty = true;
        }
        if (act.kind != CW_ACT_NONE)
            classic_nav_handle_action(app, &act, now);
    }

    ClassicWheelAction t_act;
    classic_wheel_tick(wheel, now_us(), &t_act);
    if (t_act.kind != CW_ACT_NONE)
        classic_nav_handle_action(app, &t_act, now);
}

static int write_dump(const char *path, const uint32_t *fb, size_t bytes) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        fprintf(stderr, "classic: open %s: %s\n", path, strerror(errno));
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
    printf("classic: dumped %s (%zu bytes)\n", path, bytes);
    fflush(stdout);
    return 0;
}

static ClassicScreenKind parse_screen(const char *s) {
    if (!s) return SCR_MAIN;
    if (!strcmp(s, "nowplaying")) return SCR_NOW_PLAYING;
    if (!strcmp(s, "coverflow"))  return SCR_COVERFLOW;
    if (!strcmp(s, "music"))      return SCR_MUSIC;
    if (!strcmp(s, "playlists"))  return SCR_PLAYLISTS;
    if (!strcmp(s, "artists"))    return SCR_ARTISTS;
    if (!strcmp(s, "albums"))     return SCR_ALBUMS;
    if (!strcmp(s, "songs"))      return SCR_SONGS;
    if (!strcmp(s, "folders"))    return SCR_FOLDERS;
    if (!strcmp(s, "queue"))      return SCR_QUEUE;
    if (!strcmp(s, "settings"))   return SCR_SETTINGS;
    return SCR_MAIN;
}

int main(int argc, char **argv) {
    const char *sock = NULL;
    const char *font_path = NULL;
    const char *lang_arg = NULL;
    const char *dump_path = NULL;
    const char *start_screen = NULL;
    ClassicTheme theme = CLASSIC_THEME_SILVER;
    uint32_t max_frames = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--socket") && i + 1 < argc) sock = argv[++i];
        else if (!strcmp(argv[i], "--font") && i + 1 < argc) font_path = argv[++i];
        else if (!strcmp(argv[i], "--lang") && i + 1 < argc) lang_arg = argv[++i];
        else if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
            const char *t = argv[++i];
            theme = (!strcmp(t, "black") || !strcmp(t, "dark"))
                        ? CLASSIC_THEME_BLACK
                        : CLASSIC_THEME_SILVER;
        } else if (!strcmp(argv[i], "--screen") && i + 1 < argc) {
            start_screen = argv[++i];
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            max_frames = (uint32_t)atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
            dump_path = argv[++i];
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: musicos-ui-classic [--socket PATH] [--font PATH] "
                   "[--lang zh_CN|en_US] [--theme silver|black] [--screen NAME] "
                   "[--frames N] [--dump PATH]\n");
            return 0;
        } else {
            fprintf(stderr, "classic: unknown argument %s\n", argv[i]);
            return 2;
        }
    }

    char def_sock[256];
    if (!sock) {
        mf_default_sock_path(def_sock, sizeof(def_sock));
        sock = def_sock;
    }

    ClassicApp app;
    memset(&app, 0, sizeof(app));
    app.theme = theme;
    app.body_dirty = true;
    app.dirty = true;
    init_layout(&app.layout, CLASSIC_PANEL_W, MUSICOS_PANEL_H);

    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "musicos-ui-classic";
    cfg.role = MF_ROLE_PRIMARY;
    cfg.on_event = on_mf_event;
    cfg.user_ctx = &app;
    cfg.auto_reconnect = true;

    MfErrorInfo err;
    memset(&err, 0, sizeof(err));
    for (int attempt = 0; attempt < 50 && !app.mf; attempt++) {
        cfg.transport = mf_transport_unix(sock);
        if (!cfg.transport.ctx) {
            err.code = MF_ERR_IO;
            snprintf(err.message, sizeof(err.message), "connect: %s",
                     strerror(errno));
        } else {
            app.mf = mf_open(&cfg, &err);
        }
        if (app.mf) break;
        if (err.code != MF_ERR_ROLE_TAKEN && err.code != MF_ERR_IO) break;
        struct timespec ts = { 0, 100 * 1000000L };
        nanosleep(&ts, NULL);
    }
    if (!app.mf) {
        fprintf(stderr, "classic: frontend SDK: %s (%s)\n",
                mf_error_name(err.code), err.message);
        return 1;
    }

    if (present_init(app.layout.panel_w, app.layout.panel_h) != 0) {
        fprintf(stderr, "classic: present_init failed\n");
        mf_close(app.mf);
        return 1;
    }
    g_present_ready = 1;
    if (mp_input_init(app.layout.panel_w, app.layout.panel_h) != 0)
        fprintf(stderr, "classic: no touch device, keyboard/SDL input only\n");

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)sigaction(SIGINT, &sa, NULL);

    uint32_t drawn = 0;
    bool use_gpu = (present_gpu_available() != 0);
    size_t fb_bytes = (size_t)app.layout.panel_w * (size_t)app.layout.panel_h * 4u;
    app.body_bg = (uint32_t *)calloc(1, fb_bytes);
    app.lcd_buf = (uint32_t *)calloc(CLASSIC_LCD_W * CLASSIC_LCD_H, 4u);
    if (!use_gpu || dump_path) {
        app.fb = (uint32_t *)calloc(1, fb_bytes);
        app.anim_prev_lcd = (uint32_t *)calloc(CLASSIC_LCD_W * CLASSIC_LCD_H, 4u);
    }
    app.gpu  = use_gpu ? classic_gpu_create() : NULL;
    app.lib  = classic_lib_create();
    app.art  = classic_art_create();
    app.font = classic_font_open(font_path);
    if (!app.body_bg || !app.lcd_buf || !app.lib || !app.art ||
        (!use_gpu && (!app.fb || !app.anim_prev_lcd))) {
        fprintf(stderr, "classic: out of memory\n");
        goto cleanup;
    }

    {
        const MfView *v = mf_view(app.mf);
        const char *cfg_locale = (v && v->region.present && v->region.locale[0])
                                     ? v->region.locale : NULL;
        classic_i18n_init(lang_arg, cfg_locale);
    }

    classic_lib_rebuild(app.lib, app.mf);
    classic_nav_goto(&app, parse_screen(start_screen), now_ms());

    ClassicWheel wheel;
    classic_wheel_init(&wheel);

    printf("classic: connected %s (%dx%d, gpu=%d, %lld track(s), %d album(s))\n",
           sock, app.layout.panel_w, app.layout.panel_h, use_gpu ? 1 : 0,
           (long long)mf_lib_track_count(app.mf), app.lib->album_count);
    fflush(stdout);

    uint32_t last_draw = 0;
    bool anim_more = false;
    while (!g_quit && !app.quit) {
        (void)mf_tick(app.mf);
        handle_input(&app, &wheel);
        uint32_t now = now_ms();
        classic_nav_tick(&app, now);

        bool playing_np = (mf_view(app.mf)->playback.playing &&
                           classic_top(&app)->kind == SCR_NOW_PLAYING);
        if (playing_np && (uint32_t)(now - last_draw) >= 500u)
            app.dirty = true;
        else if (dump_path && drawn < (max_frames ? max_frames : 1u) &&
                 (uint32_t)(now - last_draw) >= 80u)
            app.dirty = true;

        bool need = app.dirty || app.body_dirty || app.wheel_dirty ||
                    app.lcd_swap_pending || anim_more;
        if (!app.screen_off && need) {
            bool gpu_ok = false;
            if (app.gpu)
                gpu_ok = classic_gpu_present(app.gpu, &app, now, &anim_more);
            if (!gpu_ok && app.fb) {
                anim_more = classic_render_frame_sw(&app, now);
                present_upload_rect_bgra(app.fb, 0, 0, app.layout.panel_w,
                                         app.layout.panel_h);
                present_commit();
            }
            last_draw = now;
            drawn++;
            if (dump_path && drawn >= (max_frames ? max_frames : 1u)) {
                if (gpu_ok && app.fb &&
                    present_gpu_readback_bgra(app.fb, app.layout.panel_w,
                                              app.layout.panel_h) == 0) {
                    (void)write_dump(dump_path, app.fb, fb_bytes);
                } else if (app.fb) {
                    app.body_dirty = true;
                    app.dirty = true;
                    (void)classic_render_frame_sw(&app, now);
                    (void)write_dump(dump_path, app.fb, fb_bytes);
                }
                break;
            }
        }
        if (!dump_path && max_frames && drawn >= max_frames) break;

        int mfd = mf_poll_fd(app.mf);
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
        bool slow_anim = (anim_more && classic_top(&app)->kind == SCR_MAIN &&
                          app.anim_dir == 0 && !app.wheel_glow_until_ms);
        int wait_ms = app.screen_off ? 200
                    : slow_anim      ? 33
                    : anim_more      ? 16
                                     : 60;
        if (nfds > 0) (void)poll(pf, nfds, wait_ms);
        else {
            struct timespec ts = { 0, wait_ms * 1000000L };
            nanosleep(&ts, NULL);
        }
    }

cleanup:
    printf("classic: rendered %u frame(s)\n", drawn);
    fflush(stdout);
    mp_input_close();
    classic_gpu_destroy(app.gpu);
    classic_font_close(app.font);
    classic_art_destroy(app.art);
    classic_lib_destroy(app.lib);
    free(app.anim_prev_lcd);
    free(app.lcd_buf);
    free(app.fb);
    free(app.body_bg);
    present_close();
    mf_close(app.mf);
    return 0;
}
