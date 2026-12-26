/* core/keys.c - see core/keys.h. */
#define _GNU_SOURCE
#include "daemon/core/keys.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "daemon/core/playback.h"
#include "daemon/core/route.h"
#include "shared/log.h"

#ifdef MUSICOS_HOST
/* The desktop gets its keys through SDL (host/indev_sdl3.c); there is no
 * evdev device to own here. */
int keys_open(void) { return 0; }
int keys_poll(PlayerCore *core, unsigned *events) {
    (void)core;
    if (events) *events = 0;
    return 0;
}
int keys_fd_count(void) { return 0; }
int keys_fd_at(int idx) { (void)idx; return -1; }
void keys_close(void) {}
#else

#include <linux/input.h>
#include <sys/ioctl.h>

#define KEYS_MAX 4
static int g_fds[KEYS_MAX];
static int g_count;

static int open_one(const char *path) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    /* Accept only devices that can actually report the keys we handle; this
     * skips the touch panel and the power button's evdev companion. */
    unsigned long bits[(KEY_MAX / (8 * sizeof(unsigned long))) + 1];
    memset(bits, 0, sizeof(bits));
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) < 0) {
        close(fd);
        return -1;
    }
    /* Accept the device's own codes (Walkman icx_key reports KEY_ENTER/LEFT/
     * RIGHT for transport) and the generic media keys, so both the handheld
     * and a desktop-style keypad work. */
    static const int want[] = { KEY_ENTER, KEY_LEFT, KEY_RIGHT, KEY_VOLUMEUP,
                                KEY_VOLUMEDOWN, KEY_PLAYPAUSE, KEY_NEXTSONG,
                                KEY_PREVIOUSSONG, KEY_POWER };
    int any = 0;
    for (size_t k = 0; k < sizeof(want) / sizeof(want[0]); k++) {
        int code = want[k];
        if (code < 0 || code > KEY_MAX) continue;
        if (bits[code / (8 * sizeof(unsigned long))] &
            (1UL << (code % (8 * sizeof(unsigned long))))) {
            any = 1;
            break;
        }
    }
    if (!any) {
        close(fd);
        return -1;
    }
    return fd;
}

int keys_open(void) {
    g_count = 0;
    for (int i = 0; i < 16 && g_count < KEYS_MAX; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open_one(path);
        if (fd < 0) continue;
        g_fds[g_count++] = fd;
        LOG_I("keys", "watching %s\n", path);
    }
    return g_count;
}

int keys_fd_count(void) { return g_count; }

int keys_fd_at(int idx) {
    if (idx < 0 || idx >= g_count) return -1;
    return g_fds[idx];
}

void keys_close(void) {
    for (int i = 0; i < g_count; i++) close(g_fds[i]);
    g_count = 0;
}

/* One key action; kept separate so the mapping is auditable against the
 * player's original key handling (164/163/165/115/114, 116 = power). */
static void apply(PlayerCore *core, int code) {
    switch (code) {
    /* Walkman icx_key: the power key doubles as play/pause, the rocker as
     * prev/next (see app/app.c's key handler for the same mapping). */
    case KEY_ENTER:
    case KEY_PLAYPAUSE: core_toggle_play(core); break;
    case KEY_RIGHT:
    case KEY_NEXTSONG: core_next_delta(core, 1); break;
    case KEY_LEFT:
    case KEY_PREVIOUSSONG: core_next_delta(core, -1); break;
    case KEY_VOLUMEUP: core_adjust_volume(core, 1); break;
    case KEY_VOLUMEDOWN: core_adjust_volume(core, -1); break;
    default: break;   /* KEY_POWER: the power policy owns the long press */
    }
}

/* Power key transitions go to power.c, which owns the short/long decision
 * (cfg.long_press_ms), the backlight fade and the dialog. */
static int g_power_held;

int keys_poll(PlayerCore *core, unsigned *events) {
    if (events) *events = 0;
    if (!core || g_count == 0) return 0;
    int actions = 0;
    struct input_event ev;
    for (int i = 0; i < g_count; i++) {
        for (;;) {
            ssize_t n = read(g_fds[i], &ev, sizeof(ev));
            if (n != (ssize_t)sizeof(ev)) {
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                    break;
                if (n < 0 && errno == EINTR) continue;
                break;
            }
            if (ev.type != EV_KEY) continue;
            if (ev.code == KEY_POWER) {
                if (ev.value == 1) {
                    g_power_held = 1;
                    if (events) *events |= KEYS_EV_POWER_DOWN;
                    actions++;
                } else if (ev.value == 0 && g_power_held) {
                    g_power_held = 0;
                    if (events) *events |= KEYS_EV_POWER_UP;
                    actions++;
                }
                continue;
            }
            if (ev.value != 1) continue;  /* press only for the rest */
            apply(core, ev.code);
            actions++;
        }
    }
    return actions;
}
#endif
