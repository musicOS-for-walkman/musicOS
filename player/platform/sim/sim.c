/* sim.c - shared virtual-device state (ADR-0059).
 *
 * The model is deliberately dumb and readable: a percentage that drains while
 * unplugged and climbs while plugged, a voltage derived from it, and a few
 * latched values the UI can display.  Everything is time-based off the same
 * millisecond clock the power state machine uses, so a wasm tab that is
 * throttled in the background does not lie about the battery.
 */
#include "platform/sim/sim.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

/* Demo pace: a full discharge takes ~10 min, a full charge ~4 min.  Fast
 * enough to watch, slow enough not to boil the kettle. */
#define SIM_DRAIN_MS_PER_PCT 20000u
#define SIM_CHARGE_MS_PER_PCT 8000u

static struct {
    int battery_pct;
    int charging;
    int backlight;
    int powered_off;
    uint64_t last_ms;
    int reported_pct;
    int reported_charging;
} g_sim = {
    .battery_pct = 87,
    .charging = 0,
    .backlight = 255,
    .reported_pct = -1,
    .reported_charging = -1,
};

static uint64_t sim_now_ms(void) {
#ifdef MUSICOS_WASM
    return (uint64_t)emscripten_get_now();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
#endif
}

static int g_inited;

void sim_init(void) {
    if (g_inited) return;
    g_inited = 1;
    g_sim.last_ms = sim_now_ms();
    const char *b = getenv("SIM_BATTERY");
    if (b && b[0]) sim_set_battery(atoi(b));
    const char *c = getenv("SIM_CHARGER");
    if (c && c[0]) g_sim.charging = atoi(c) != 0;
}

void sim_get(SimSnapshot *out) {
    if (!out) return;
    sim_init();
    out->battery_pct = g_sim.battery_pct;
    out->charging = g_sim.charging;
    out->backlight = g_sim.backlight;
    out->powered_off = g_sim.powered_off;
}

static void sim_advance(void) {
    uint64_t now = sim_now_ms();
    if (g_sim.last_ms == 0 || now < g_sim.last_ms) {
        g_sim.last_ms = now;
        return;
    }
    uint64_t dt = now - g_sim.last_ms;
    g_sim.last_ms = now;
    if (g_sim.powered_off) return;

    uint64_t per = g_sim.charging ? SIM_CHARGE_MS_PER_PCT : SIM_DRAIN_MS_PER_PCT;
    static uint64_t carry;
    carry += dt;
    while (carry >= per) {
        carry -= per;
        if (g_sim.charging) {
            if (g_sim.battery_pct < 100) g_sim.battery_pct++;
        } else if (g_sim.battery_pct > 0) {
            g_sim.battery_pct--;
        }
    }
}

#ifdef MUSICOS_WASM
EM_JS(void, sim_ui_backlight, (int value), {
  if (Module.musicosSimBacklight) Module.musicosSimBacklight(value);
});
#else
static void sim_ui_backlight(int value) { (void)value; }
#endif

#ifdef MUSICOS_WASM
/* Push the model to the dev panel when it changes. */
EM_JS(void, sim_ui_report, (int pct, int charging), {
  if (Module.musicosSimUpdate) Module.musicosSimUpdate(pct, charging);
});
#else
static void sim_ui_report(int pct, int charging) {
    (void)pct;
    (void)charging;
}
#endif

int sim_battery_read(int *pct, int *charging, int *voltage_mv, int *external) {
    sim_init();
    sim_advance();
    if (g_sim.battery_pct != g_sim.reported_pct ||
        g_sim.charging != g_sim.reported_charging) {
        g_sim.reported_pct = g_sim.battery_pct;
        g_sim.reported_charging = g_sim.charging;
        sim_ui_report(g_sim.battery_pct, g_sim.charging);
    }
    if (pct) *pct = g_sim.battery_pct;
    if (charging) *charging = g_sim.charging;
    if (external) *external = g_sim.charging;
    /* 3.40 V empty .. 4.23 V full, the range the real pack reports. */
    if (voltage_mv)
        *voltage_mv = 3400 + (4230 - 3400) * g_sim.battery_pct / 100;
    return 0;
}

void sim_set_battery(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    g_sim.battery_pct = pct;
    g_sim.last_ms = sim_now_ms();
}

void sim_set_charger(int on) {
    g_sim.charging = on ? 1 : 0;
}

void sim_set_backlight(int value) {
    if (value < 0) value = 0;
    if (value > 255) value = 255;
    if (g_sim.backlight == value) return;
    g_sim.backlight = value;
    /* The demo has no backlight hardware; the page darkens the screen area. */
    sim_ui_backlight(value);
}

#ifdef MUSICOS_WASM
EM_JS(void, sim_ui_poweroff, (int reboot), {
  if (Module.musicosSimPowerOff) Module.musicosSimPowerOff(!!reboot);
});
#else
static void sim_ui_poweroff(int reboot) { (void)reboot; }
#endif

void sim_poweroff(int reboot) {
    if (g_sim.powered_off) return;
    g_sim.powered_off = 1;
    LOG_I("sim", "power %s requested\n", reboot ? "reboot" : "off");
    sim_ui_poweroff(reboot);
#ifdef MUSICOS_WASM
    /* Stop app_loop_step(); the page keeps the last frame behind the blackout
     * and the panel's power switch reboots it. */
    emscripten_cancel_main_loop();
#endif
}
