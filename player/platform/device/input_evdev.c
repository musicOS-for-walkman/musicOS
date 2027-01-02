// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
/* input_evdev.c - raw Linux evdev touch & optional side-key input (no LVGL). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "musicos_platform/input.h"
#include "../common/mp_input_queue.h"
#include "../common/mp_log_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BITS_LONGS(n) (((n) + 8 * sizeof(unsigned long) - 1) / \
                       (8 * sizeof(unsigned long)))
#define ABS_BITS_LONGS BITS_LONGS(ABS_CNT)
#define KEY_BITS_LONGS BITS_LONGS(KEY_CNT)

typedef struct EvdevTouch {
    int  fd;
    int  w;
    int  h;
    int  min_x;
    int  max_x;
    int  min_y;
    int  max_y;
    int  x;
    int  y;
    int  last_sent_x;
    int  last_sent_y;
    bool down;
    bool pos_dirty;
} EvdevTouch;

static EvdevTouch   g_touch = { -1, 480, 800, 0, 959, 0, 1599, 0, 0, -1, -1, false, false };
static int          g_key_fd = -1;
static bool         g_hold;
static MpInputQueue g_queue;
static MpTouchTrace g_trace;

static int bits_isset(const unsigned long *bits, int bit) {
    return (bits[bit / (int)(8 * sizeof(unsigned long))] &
            (1ul << (bit % (int)(8 * sizeof(unsigned long))))) != 0;
}

static uint64_t ev_time_us(const struct input_event *ev) {
    return (uint64_t)ev->time.tv_sec * 1000000u + (uint64_t)ev->time.tv_usec;
}

/* Sony's wm_key.ko reports the HOLD slider as KEY_H: down while engaged. */
#define KEY_WALKMAN_HOLD KEY_H

static void push_hold(bool on, uint64_t ts) {
    if (on == g_hold) return;
    g_hold = on;
    MpInputEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MP_IN_HOLD;
    ev.pressed = on;
    ev.timestamp_us = ts;
    mp__iq_push(&g_queue, &ev);
}

/* The slider is a level, not a press: it may have moved before the shell
 * started, while the panel was off, or in a dropped event batch. */
static void sync_hold(void) {
    unsigned long down[KEY_BITS_LONGS] = {0};
    if (g_key_fd < 0 || ioctl(g_key_fd, EVIOCGKEY(sizeof(down)), down) < 0)
        return;
    push_hold(bits_isset(down, KEY_WALKMAN_HOLD) != 0, mp__mono_us());
}

static int touch_candidate_score(int fd) {
    unsigned long abs_bits[ABS_BITS_LONGS] = {0};
    unsigned long key_bits[KEY_BITS_LONGS] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) < 0) return -1;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) return -1;
    if (!bits_isset(key_bits, BTN_TOUCH)) return -1;
    int has_mt = bits_isset(abs_bits, ABS_MT_POSITION_X) &&
                 bits_isset(abs_bits, ABS_MT_POSITION_Y);
    int has_st = bits_isset(abs_bits, ABS_X) && bits_isset(abs_bits, ABS_Y);
    int has_pressure = bits_isset(abs_bits, ABS_PRESSURE) ||
                       bits_isset(abs_bits, ABS_MT_PRESSURE);
    if (has_mt) return 3;
    if (has_st && has_pressure) return 2;
    if (has_st) return 1;
    return -1;
}

static int find_touch_device(char *name_out, size_t cap) {
    int best_fd = -1;
    int best_score = 0;
    for (int i = 0; i < 32; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        int score = touch_candidate_score(fd);
        if (score > best_score) {
            char name[80] = "";
            (void)ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
            if (best_fd >= 0) close(best_fd);
            best_fd = fd;
            best_score = score;
            snprintf(name_out, cap, "%s", name);
            continue;
        }
        close(fd);
    }
    return best_fd;
}

static int key_device_wanted(int fd) {
    unsigned long key_bits[KEY_BITS_LONGS] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0)
        return 0;
    if (bits_isset(key_bits, KEY_POWER)) return 0;
    static const int want[] = {
        KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_PLAYPAUSE,
        KEY_NEXTSONG, KEY_PREVIOUSSONG, KEY_ENTER, KEY_LEFT, KEY_RIGHT
    };
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++)
        if (bits_isset(key_bits, want[i])) return 1;
    return 0;
}

static int open_key_device(void) {
    for (int i = 0; i < 32; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (!key_device_wanted(fd) || ioctl(fd, EVIOCGRAB, 1) != 0) {
            close(fd);
            continue;
        }
        mp__log("input", "key grab %s fd=%d\n", path, fd);
        return fd;
    }
    return -1;
}

int mp_input_init(int w, int h) {
    EvdevTouch *t = &g_touch;
    mp_input_close();
    memset(&g_trace, 0, sizeof(g_trace));
    mp__iq_reset(&g_queue);

    t->w = w > 0 ? w : 480;
    t->h = h > 0 ? h : 800;
    t->x = t->w / 2;
    t->y = t->h / 2;
    t->last_sent_x = -1;
    t->last_sent_y = -1;
    t->down = false;
    t->pos_dirty = false;

    char dev_name[80] = "";
    t->fd = find_touch_device(dev_name, sizeof(dev_name));
    if (t->fd < 0) {
        t->fd = open("/dev/input/event1", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        snprintf(dev_name, sizeof(dev_name), "event1 (fallback)");
    }
    if (t->fd < 0) {
        mp__log("input", "no touch device found: %s\n", strerror(errno));
        return -1;
    }

    struct input_absinfo ai;
    if (ioctl(t->fd, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0 &&
        ai.maximum > ai.minimum) {
        t->min_x = ai.minimum;
        t->max_x = ai.maximum;
    } else if (ioctl(t->fd, EVIOCGABS(ABS_X), &ai) == 0) {
        t->min_x = ai.minimum;
        t->max_x = ai.maximum;
    }
    if (ioctl(t->fd, EVIOCGABS(ABS_MT_POSITION_Y), &ai) == 0 &&
        ai.maximum > ai.minimum) {
        t->min_y = ai.minimum;
        t->max_y = ai.maximum;
    } else if (ioctl(t->fd, EVIOCGABS(ABS_Y), &ai) == 0) {
        t->min_y = ai.minimum;
        t->max_y = ai.maximum;
    }

    int grab = ioctl(t->fd, EVIOCGRAB, 1);
    mp__log("input", "touch %s: %d..%d x %d..%d -> %dx%d grab=%d\n",
            dev_name, t->min_x, t->max_x, t->min_y, t->max_y,
            t->w, t->h, grab);
    return 0;
}

void mp_input_close(void) {
    if (g_touch.fd >= 0) {
        (void)ioctl(g_touch.fd, EVIOCGRAB, 0);
        close(g_touch.fd);
        g_touch.fd = -1;
    }
    mp_input_set_key_grab(false);
    g_hold = false;
    mp__iq_reset(&g_queue);
}

void mp_input_set_key_grab(bool on) {
    if (!on) {
        if (g_key_fd >= 0) {
            (void)ioctl(g_key_fd, EVIOCGRAB, 0);
            close(g_key_fd);
            g_key_fd = -1;
        }
        return;
    }
    if (g_key_fd < 0) {
        g_key_fd = open_key_device();
        sync_hold();
    }
}

static void drain_touch(void) {
    EvdevTouch *t = &g_touch;
    if (t->fd < 0) return;

    bool pending_press = false;
    bool pending_release = false;

    for (;;) {
        struct input_event ie;
        ssize_t n = read(t->fd, &ie, sizeof(ie));
        if (n != (ssize_t)sizeof(ie)) break;

        if (ie.type == EV_ABS) {
            if (ie.code == ABS_MT_POSITION_X || ie.code == ABS_X) {
                t->x = mp__map_axis(ie.value, t->min_x, t->max_x, t->w);
                t->pos_dirty = true;
            } else if (ie.code == ABS_MT_POSITION_Y || ie.code == ABS_Y) {
                t->y = mp__map_axis(ie.value, t->min_y, t->max_y, t->h);
                t->pos_dirty = true;
            }
        } else if (ie.type == EV_KEY && ie.code == BTN_TOUCH) {
            bool now_down = ie.value != 0;
            if (now_down && !t->down) {
                t->down = true;
                pending_press = true;
                pending_release = false;
            } else if (!now_down && t->down) {
                t->down = false;
                pending_release = true;
            }
        } else if (ie.type == EV_SYN && ie.code == SYN_REPORT) {
            uint64_t ts = ev_time_us(&ie);
            if (pending_press) {
                MpInputEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.kind = MP_IN_PRESS;
                ev.x = t->x;
                ev.y = t->y;
                ev.pressed = true;
                ev.timestamp_us = ts;
                mp__iq_push(&g_queue, &ev);
                t->last_sent_x = t->x;
                t->last_sent_y = t->y;
                t->pos_dirty = false;
                mp__touch_trace_frame(&g_trace, ts);
                pending_press = false;
            }
            if (pending_release) {
                MpInputEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.kind = MP_IN_RELEASE;
                ev.x = t->x;
                ev.y = t->y;
                ev.pressed = false;
                ev.timestamp_us = ts;
                mp__iq_push(&g_queue, &ev);
                t->last_sent_x = t->x;
                t->last_sent_y = t->y;
                t->pos_dirty = false;
                mp__touch_trace_release(&g_trace);
                pending_release = false;
            } else if (t->down) {
                mp__touch_trace_frame(&g_trace, ts);
                if (t->pos_dirty &&
                    (t->x != t->last_sent_x || t->y != t->last_sent_y)) {
                    MpInputEvent ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.kind = MP_IN_MOVE;
                    ev.x = t->x;
                    ev.y = t->y;
                    ev.pressed = true;
                    ev.timestamp_us = ts;
                    mp__iq_push(&g_queue, &ev);
                    t->last_sent_x = t->x;
                    t->last_sent_y = t->y;
                }
                t->pos_dirty = false;
            }
        }
    }
}

static void drain_keys(void) {
    if (g_key_fd < 0) return;
    for (;;) {
        struct input_event ie;
        ssize_t n = read(g_key_fd, &ie, sizeof(ie));
        if (n != (ssize_t)sizeof(ie)) break;
        if (ie.type == EV_SYN && ie.code == SYN_DROPPED) sync_hold();
        if (ie.type != EV_KEY || ie.code == KEY_POWER) continue;
        if (ie.code == KEY_WALKMAN_HOLD) {
            push_hold(ie.value != 0, ev_time_us(&ie));
            continue;
        }
        bool repeat_ok = (ie.code == KEY_VOLUMEUP || ie.code == KEY_VOLUMEDOWN);
        if (ie.value == 1 || (ie.value == 2 && repeat_ok)) {
            MpInputEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = MP_IN_KEY;
            ev.keycode = ie.code;
            ev.repeat = (ie.value == 2);
            ev.timestamp_us = ev_time_us(&ie);
            mp__iq_push(&g_queue, &ev);
        }
    }
}

int mp_input_poll(MpInputEvent *out) {
    if (!out) return 0;
    drain_touch();
    drain_keys();
    return mp__iq_pop(&g_queue, out) ? 1 : 0;
}

bool mp_input_key_down(int keycode) {
    unsigned long down[KEY_BITS_LONGS] = {0};
    if (g_key_fd < 0 || keycode < 0 || keycode > KEY_MAX) return false;
    if (ioctl(g_key_fd, EVIOCGKEY(sizeof(down)), down) < 0) return false;
    return bits_isset(down, keycode);
}

int mp_input_fd(void) { return g_touch.fd; }
int mp_input_key_fd(void) { return g_key_fd; }

uint32_t mp_input_touch_frames(void) { return g_trace.frames; }

void mp_input_touch_trace(MpTouchTrace *out) {
    if (out) *out = g_trace;
}

bool mp_input_should_quit(void) { return false; }

void mp_input_idle(int ms) {
    if (ms > 0) (void)poll(NULL, 0, ms);
}
