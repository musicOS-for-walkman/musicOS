/* power_internal.h - layout shared by power.c and its extracted modules.
 *
 * power.h keeps `struct Power` opaque; only the state machine and the
 * backlight module need the fields.  Extracted so power.c stays under the A10
 * ratchet without dropping the documentation that explains the fields.
 */
#ifndef PLAYER_POWER_INTERNAL_H
#define PLAYER_POWER_INTERNAL_H

#include <stdint.h>

#include "shared/power.h"

struct Power {
    PowerConfig cfg;
    PowerHooks hooks;
    const PowerPlatform *plat;

    PowerState state;
    uint64_t now_ms;
    uint64_t state_ms;
    uint64_t last_input_ms;    /* idle-shutdown origin (user input / pause) */
    uint64_t last_activity_ms; /* dim/screen-off origin; resume refreshes it */
    uint64_t screen_off_ms;
    uint64_t cpu_stage_ms;
    uint64_t last_xrun_ms;

    int bl_valid;
    int bl_saved;
    int bl_max;
    int bl_cur;
    int bl_fade_active;
    int bl_fade_from;
    int bl_fade_to;
    uint64_t bl_fade_ms;
    /* Screen-off must not cut the panel before the backlight ramp reaches 0,
     * otherwise MTKFB_POWEROFF blacks the screen and the fade is invisible. */
    int panel_off_pending;

    int cpu_active;
    int cpu_stage;
    uint64_t cpu_fail_ms;
    int cpu_locked;          /* min==max frequency lock applied (screen/touch) */
    int cpu_touch_lock;      /* the lock belongs to POWER_PERF_TOUCH */
    uint64_t cpu_lock_fail_ms;
    PowerCpuPolicy cpu_policy;
    int pending_xrun;
    unsigned last_xruns;

    /* POWER_PERF_TOUCH gesture state.  `touch_down` survives stationary
     * fingers (no per-frame events); lift schedules the release. */
    int touch_down;
    uint64_t touch_lock_until_ms;

    int key_down;
    int key_long_fired;
    int key_woke;
    uint64_t key_down_ms;

    int playing;
    int paused;
    PowerMode mode;

    /* Sony autosleep gate (ADR-0034).  sleep_ok_ms starts when every blocker
     * first cleared; the lock is released after SLEEP_GRACE_MS. */
    uint64_t sleep_ok_ms;
    uint64_t sleep_veto_until; /* app vetoed an arm; retry after this time */
    int sleep_allowed;      /* wake lock released; kernel may enter mem */
    int wake_lock_held;     /* musicos_power is held */
    int autosleep_on;       /* /sys/power/autosleep currently "mem" */
    int autosleep_ready;    /* platform has a usable autosleep_set */
    int display_prepared;   /* prepare_suspend ran; resume_display pending */
    uint64_t resume_ms;     /* last resume; 2 s input guard for idle off */
    uint64_t resume_guard_ms; /* suppress the power key that woke the device */
    int alarm_armed;
    int64_t alarm_deadline_s;

    uint64_t last_state_ms;

    PowerBattery batt;
    uint64_t batt_next_ms;
    int low_warned;
    uint64_t low_since_ms;

    char log_path[256];
    char state_path[256];

    /* Generic mem-suspend inhibitors (ADR-0101). */
    struct {
        char tag[32];
        int count;
    } mem_inhibitors[8];
};


/* Backlight module (power_backlight.c).  All values are in the platform's
 * raw brightness units (0..bl_max). */
void bl_apply(Power *p, int value);
void bl_save(Power *p);
void bl_apply_config_pct(Power *p);
void bl_fade_to(Power *p, int target, uint64_t now);
void bl_fade_tick(Power *p, uint64_t now);
int dim_level(const Power *p);

#endif /* PLAYER_POWER_INTERNAL_H */
