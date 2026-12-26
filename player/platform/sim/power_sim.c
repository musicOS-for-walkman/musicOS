/* power_sim.c - the virtual device's power platform (ADR-0059).
 *
 * Same shape as power_sysfs.c, but every sysfs node is replaced by the sim
 * model in sim/sim.c: the battery drains and charges, the backlight is only
 * recorded, suspend/wake-lock/alarm are accepted and ignored, and "shutdown"
 * hands the page over to a "powered off" overlay instead of powering anything
 * off.  power.c itself is unchanged and still owns the state machine.
 */
#include "shared/power.h"
#include "shared/log.h"
#include "platform/sim/sim.h"

#include <stdio.h>
#include <string.h>

#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

static int sim_backlight_get(int *value, int *max_value) {
    SimSnapshot s;
    sim_get(&s);
    if (value) *value = s.backlight;
    if (max_value) *max_value = 255;
    return 0;
}

static int sim_backlight_set(int value) {
    sim_set_backlight(value);
    return 0;
}

static int sim_cpu_apply(const PowerCpuPolicy *policy) {
    (void)policy;
    return 0;
}

static void sim_cpu_restore(void) {}

static int sim_wake_lock(const char *name) {
    (void)name;
    return 0;
}

static int sim_wake_unlock(const char *name) {
    (void)name;
    return 0;
}

static int sim_autosleep_set(int enable) {
    (void)enable;
    return 0;
}

static int sim_request_on(void) { return 0; }

static int sim_alarm_arm(int64_t epoch_s) {
    (void)epoch_s;
    return 0;
}

static int sim_alarm_cancel(void) { return 0; }

static int sim_battery_read_platform(PowerBattery *out) {
    if (!out) return -1;
    int pct = 0, charging = 0, mv = 0, external = 0;
    if (sim_battery_read(&pct, &charging, &mv, &external) != 0) return -1;
    memset(out, 0, sizeof(*out));
    out->present = 1;
    out->capacity = pct;
    out->voltage_uv = mv * 1000;
    out->charging = charging;
    out->external_power = external;
    return 0;
}

static int sim_shutdown(int reboot) {
    sim_poweroff(reboot);
#ifdef MUSICOS_WASM
    /* Stop the app loop; the page shows a "powered off" overlay and a reload
     * button.  There is no kernel to hand control to. */
    emscripten_cancel_main_loop();
    return 0;
#else
    /* Keep the desktop harness alive; it is somebody's session. */
    LOG_I("power", "sim: %s acknowledged (process stays up)\n",
            reboot ? "reboot" : "poweroff");
    return -1;
#endif
}

static const PowerPlatform SIM_PLATFORM = {
    .backlight_get = sim_backlight_get,
    .backlight_set = sim_backlight_set,
    .cpu_apply = sim_cpu_apply,
    .cpu_restore = sim_cpu_restore,
    .wake_lock = sim_wake_lock,
    .wake_unlock = sim_wake_unlock,
    .autosleep_set = sim_autosleep_set,
    .request_on = sim_request_on,
    .alarm_arm = sim_alarm_arm,
    .alarm_cancel = sim_alarm_cancel,
    .battery_read = sim_battery_read_platform,
    .shutdown = sim_shutdown,
    .name = "sim",
};

const PowerPlatform *power_platform_device(void) { return &SIM_PLATFORM; }

/* --power-status one-liner; mirrors the device format closely enough to read. */
void power_platform_describe(char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    SimSnapshot s;
    sim_get(&s);
    snprintf(buf, cap,
             "platform=sim battery=%d%% charging=%d backlight=%d/255 "
             "cpu=virtual wake_lock=virtual autosleep=virtual",
             s.battery_pct, s.charging, s.backlight);
}
