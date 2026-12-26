/* power.c - power state machine, config persistence and diagnostics.
 *
 * No sysfs here: all platform access goes through PowerPlatform and all UI
 * feedback through PowerHooks, so power_test (host) can drive the real state
 * machine with fake hardware.  See power.h and docs/power-management.md.
 */
#define _GNU_SOURCE
#include "shared/power.h"
#include "power_internal.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LOG_ROTATE_BYTES (128 * 1024)
#define CPU_DELAY_MS       2000u   /* let the ALSA FIFO refill before downclock */
#define CPU_HOLD_MS       30000u   /* keep a stage at least this long */
#define CPU_XRUN_POLL_MS   1000u
#define BATT_POLL_MS       5000u

/* Sony model (ADR-0034): hold a wake lock while the player wants to stay
 * awake; after screen off + paused + battery + no blocker for 10 s, arm the
 * RTC alarm and release the lock.  The kernel's autosleep then enters mem
 * when its wakeup sources are clean.  We never write mem directly. */
#define SLEEP_GRACE_MS          10000u
#define SLEEP_VETO_MS           60000u
#define SLEEP_RESUME_GUARD_MS    2000u
#define POWER_WAKE_LOCK          "musicos_power"

/* Screen-off playback ladder (ADR-0014): raise only, never lower within one
 * screen-off session.  Level 3 also brings cpu1 back after a 1300 MHz step. */
static const int STAGE_KHZ[POWER_CPU_STAGES] = {747500, 1040000, 1300000, 1300000};
static const int STAGE_CPU1[POWER_CPU_STAGES] = {0, 0, 0, 1};

/* Screen-on performance lock (ADR-0069): pin scaling_min_freq ==
 * scaling_max_freq at the top OPP.  The A7 has no cpuidle, so this trades idle
 * power for UI latency; the screen-off path restores the original floor. */
#define CPU_SCREEN_ON_KHZ 1300000

static int arm_idle_alarm(Power *p, uint64_t now);
static void cancel_idle_alarm(Power *p);
static int power_lock_acquire(Power *p, const char *why);
static int power_autosleep_set(Power *p, int on);
static void power_wake_restore(Power *p, const char *why, int restore_display);
static void cpu_policy_release(Power *p, const char *reason);

/* ------------------------------------------------------------------ */
/* config                                                              */
/* ------------------------------------------------------------------ */

/* PowerConfig defaults/clamp/parse/load/save live in power_config.c: they are
 * pure serialisation with no state machine, and power_test compiles both. */

/* ------------------------------------------------------------------ */
/* logging / state file                                                */
/* ------------------------------------------------------------------ */

static void power_log(Power *p, const char *fmt, ...) {
    if (!p) return;
    char body[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    LOG_I("power", "%s\n", body);
    if (p->log_path[0])
        log_append_file(p->log_path, LOG_ROTATE_BYTES, body);
}

/* Per-gesture diagnostics (POWER_PERF_TOUCH locks and unlocks on every finger
 * down/up) go to stderr only.  appending them to power.log wrote to the VFAT
 * /contents partition dozens of times per minute in normal use
 * (2026-11-24 review SYS-04).  MUSICOS_LOG=debug still shows them. */
static void power_log_dbg(Power *p, const char *fmt, ...) {
    if (!p) return;
    char body[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    LOG_D("power", "%s\n", body);
}

static void write_state_file(Power *p);

/* /run is tmpfs, but there is no point rewriting it 60 times a second. */
static void write_state_file_throttled(Power *p) {
    if (!p) return;
    if (p->last_state_ms && p->now_ms - p->last_state_ms < 1000u) return;
    p->last_state_ms = p->now_ms;
    write_state_file(p);
}

static void write_state_file(Power *p) {
    if (!p || !p->state_path[0]) return;
    unsigned long long idle_s =
        (p->now_ms >= p->last_input_ms ? p->now_ms - p->last_input_ms : 0) / 1000u;
    unsigned long long screen_s =
        (p->now_ms >= p->last_activity_ms ? p->now_ms - p->last_activity_ms : 0) / 1000u;
    char line[512];
    int n = snprintf(line, sizeof(line),
                     "state=%s playing=%d mode=%s cpu_stage=%d cpu_lock=%d "
                     "perf=%d touch=%d "
                     "idle_s=%llu screen_s=%llu auto_suspend=%d autosleep=%s "
                     "wlock=%d sleep=%d alarm=%lld\n",
                     power_state_name(p->state), p->playing,
                     p->mode == POWER_MODE_LOCAL ? "local" : "external",
                     p->cpu_active ? p->cpu_stage : -1, p->cpu_locked,
                     p->cfg.perf_mode, p->cpu_touch_lock,
                     idle_s, screen_s, p->cfg.auto_suspend,
                     !p->autosleep_ready ? "unavailable" :
                         (p->autosleep_on ? "mem" : "off"),
                     p->wake_lock_held, p->sleep_allowed,
                     (long long)(p->alarm_armed ? p->alarm_deadline_s : 0));
    if (n <= 0) return;
    int fd = open(p->state_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    (void)!write(fd, line, (size_t)n);
    close(fd);
}

/* ------------------------------------------------------------------ */
/* state helpers                                                       */
/* ------------------------------------------------------------------ */

static void publish_state(Power *p, PowerState state, const char *reason,
                          uint64_t now) {
    if (p->state == state) return;
    PowerState old = p->state;
    p->state = state;
    p->state_ms = now;
    p->now_ms = now;
    p->last_state_ms = now;
    power_log(p, "state %s -> %s reason=%s playing=%d",
              power_state_name(old), power_state_name(state),
              reason ? reason : "-", p->playing);
    write_state_file(p);
    if (p->hooks.on_state)
        p->hooks.on_state(p->hooks.ctx, state, reason ? reason : "");
}

static int query_playing(Power *p) {
    return p->hooks.audio_playing && p->hooks.audio_playing(p->hooks.ctx) ? 1 : 0;
}

static int query_paused(Power *p) {
    return p->hooks.audio_paused && p->hooks.audio_paused(p->hooks.ctx) ? 1 : 0;
}

static unsigned query_xruns(Power *p) {
    return p->hooks.audio_xruns ? p->hooks.audio_xruns(p->hooks.ctx) : 0;
}

static void ui_refresh(Power *p, int ms) {
    if (p->hooks.set_ui_refresh_ms)
        p->hooks.set_ui_refresh_ms(p->hooks.ctx, ms);
}

/* Pin the CPU at the top OPP.  Unlike the screen-off ladder this does not take
 * the audio wake lock; it only changes the cpufreq floor/ceiling.  A failed
 * write is retried after CPU_HOLD_MS, not per tick.  The screen-on path and
 * the touch path share the same policy; `touch` is only used for logging and
 * for deciding which release path owns the lock. */
static void cpu_top_lock(Power *p, const char *reason, int touch) {
    if (!p || p->cpu_locked || !p->plat || !p->plat->cpu_apply) return;
    if (p->cpu_lock_fail_ms && p->now_ms >= p->cpu_lock_fail_ms &&
        p->now_ms - p->cpu_lock_fail_ms < CPU_HOLD_MS)
        return;
    PowerCpuPolicy policy = {
        .cpu1_online = -1,
        .min_khz = CPU_SCREEN_ON_KHZ,
        .max_khz = CPU_SCREEN_ON_KHZ,
    };
    int rc = p->plat->cpu_apply(&policy);
    if (rc != 0) {
        if (p->plat->cpu_restore) p->plat->cpu_restore();
        p->cpu_lock_fail_ms = p->now_ms ? p->now_ms : 1;
        if (touch)
            power_log_dbg(p, "cpu touch lock failed rc=%d, retry after %us",
                          rc, CPU_HOLD_MS / 1000u);
        else
            power_log(p, "cpu screen lock failed rc=%d, retry after %us", rc,
                      CPU_HOLD_MS / 1000u);
        return;
    }
    p->cpu_policy = policy;
    p->cpu_locked = 1;
    p->cpu_touch_lock = touch ? 1 : 0;
    p->cpu_lock_fail_ms = 0;
    if (touch)
        power_log_dbg(p, "cpu touch lock min_khz=%d max_khz=%d reason=%s",
                      policy.min_khz, policy.max_khz, reason ? reason : "-");
    else
        power_log(p, "cpu screen lock min_khz=%d max_khz=%d reason=%s",
                  policy.min_khz, policy.max_khz, reason ? reason : "-");
}

/* ADR-0069 lock.  Only the default screen-on performance mode owns it; the
 * touch/off modes keep the governor alone on every wake/resume path. */
static void cpu_screen_lock(Power *p, const char *reason) {
    if (!p || p->cfg.perf_mode != POWER_PERF_SCREEN_ON) return;
    if (p->cpu_locked && p->cpu_touch_lock) cpu_policy_release(p, "screen_lock");
    cpu_top_lock(p, reason, 0);
}

/* POWER_PERF_TOUCH: lock while a finger is down, release after the hold
 * window.  Called from the input callback, which can run before the first
 * power_tick(), so now_ms may be stale; set it first. */
static void cpu_touch_lock(Power *p, const char *reason) {
    if (!p || p->cfg.perf_mode != POWER_PERF_TOUCH) return;
    if (p->state == POWER_SCREEN_OFF || p->state == POWER_SHUTTING_DOWN) return;
    if (p->cpu_locked && !p->cpu_touch_lock) return; /* screen lock owns it */
    cpu_top_lock(p, reason, 1);
    if (p->cpu_touch_lock) p->touch_lock_until_ms = 0;
}

static void cpu_touch_release(Power *p, const char *reason) {
    if (!p || !p->cpu_touch_lock) return;
    if (p->cpu_active) return;               /* audio ladder owns the policy */
    if (p->plat && p->plat->cpu_restore) p->plat->cpu_restore();
    p->cpu_locked = 0;
    p->cpu_touch_lock = 0;
    p->touch_lock_until_ms = 0;
    power_log_dbg(p, "cpu touch restore reason=%s", reason ? reason : "-");
}

static void cpu_policy_release(Power *p, const char *reason) {
    if (!p || (!p->cpu_active && !p->cpu_locked)) return;
    int had_audio_lock = p->cpu_active;
    if (p->plat && p->plat->cpu_restore) p->plat->cpu_restore();
    if (had_audio_lock && p->plat && p->plat->wake_unlock)
        p->plat->wake_unlock("musicos_audio");
    p->cpu_active = 0;
    p->cpu_locked = 0;
    p->cpu_touch_lock = 0;
    p->touch_lock_until_ms = 0;
    p->cpu_stage = 0;
    p->pending_xrun = 0;
    power_log(p, "cpu restore reason=%s", reason ? reason : "-");
}

static void cpu_policy_apply(Power *p, int stage, uint64_t now) {
    if (!p->plat || !p->plat->cpu_apply) return;
    PowerCpuPolicy policy;
    if (stage < 0) stage = 0;
    if (stage >= POWER_CPU_STAGES) stage = POWER_CPU_STAGES - 1;
    policy.cpu1_online = STAGE_CPU1[stage];
    policy.min_khz = 0; /* original 598 MHz floor, saved by the platform */
    policy.max_khz = STAGE_KHZ[stage];
    int rc = p->plat->cpu_apply(&policy);
    p->cpu_stage_ms = now;
    p->last_xrun_ms = now;
    p->pending_xrun = 0;
    if (rc != 0) {
        /* A partial sysfs write must not leave a half-applied policy; restore
         * and retry no sooner than one CPU_HOLD_MS later (never every tick). */
        power_log(p, "cpu apply failed stage=%d rc=%d, restoring", stage, rc);
        if (p->plat->cpu_restore) p->plat->cpu_restore();
        if (p->plat->wake_unlock) p->plat->wake_unlock("musicos_audio");
        p->cpu_active = 0;
        p->cpu_locked = 0;
        p->cpu_touch_lock = 0;
        p->cpu_stage = 0;
        p->cpu_fail_ms = now;
        return;
    }
    p->cpu_policy = policy;
    p->cpu_stage = stage;
    p->last_xruns = query_xruns(p);
    p->cpu_active = 1;
    p->cpu_locked = 0;
    p->cpu_fail_ms = 0;
    power_log(p, "cpu stage=%d min_khz=%d max_khz=%d cpu1_online=%d rc=%d",
              stage, policy.min_khz, policy.max_khz, policy.cpu1_online, rc);
    if (p->plat->wake_lock) p->plat->wake_lock("musicos_audio");
}

static int power_lock_acquire(Power *p, const char *why) {
    if (!p || !p->cfg.auto_suspend) return 0;
    if (p->wake_lock_held) return 1;
    if (!p->plat || !p->plat->wake_lock) {
        power_log(p, "wake lock unavailable (%s)", why ? why : "-");
        return 0;
    }
    if (p->plat->wake_lock(POWER_WAKE_LOCK) != 0) {
        power_log(p, "wake lock acquire failed (%s)", why ? why : "-");
        return 0;
    }
    p->wake_lock_held = 1;
    power_log(p, "wake lock held: %s", why ? why : "-");
    return 1;
}

static int power_lock_release(Power *p, const char *why) {
    if (!p || !p->wake_lock_held) return 1;
    if (!p->plat || !p->plat->wake_unlock ||
        p->plat->wake_unlock(POWER_WAKE_LOCK) != 0) {
        power_log(p, "wake lock release failed (%s)", why ? why : "-");
        return 0;
    }
    p->wake_lock_held = 0;
    power_log(p, "wake lock released: %s", why ? why : "-");
    return 1;
}

static int power_autosleep_set(Power *p, int on) {
    if (!p || !p->plat || !p->plat->autosleep_set) {
        if (p) p->autosleep_ready = 0;
        if (p) power_log(p, "autosleep unavailable");
        return -1;
    }
    if (p->plat->autosleep_set(on ? 1 : 0) != 0) {
        p->autosleep_on = 0;
        p->autosleep_ready = 0;
        power_log(p, "autosleep %s failed", on ? "arm" : "disarm");
        return -1;
    }
    p->autosleep_on = on ? 1 : 0;
    if (on) p->autosleep_ready = 1;
    power_log(p, "autosleep=%s", on ? "mem" : "off");
    return 0;
}

/* Close the sleep gate: anything that needs the device awake (input, charger,
 * playback, scan, dialog) calls this before touching the UI.  The wake lock is
 * acquired first so autosleep cannot re-enter while late_resume runs. */
static void power_wake_restore(Power *p, const char *why, int restore_display) {
    if (!p) return;
    if (!p->sleep_allowed && !p->display_prepared && !p->autosleep_on) return;
    int was_prepared = p->display_prepared;
    (void)power_lock_acquire(p, why);
    if (p->autosleep_on) (void)power_autosleep_set(p, 0);
    cancel_idle_alarm(p);
    if (restore_display && p->display_prepared) {
        if (p->hooks.resume_display) {
            int rc = p->hooks.resume_display(p->hooks.ctx);
            if (rc == 0) {
                p->display_prepared = 0;
            } else {
                /* Keep the prepared flag so a later wake path can retry;
                 * clearing it on failure left the panel black with the state
                 * machine believing recovery was complete. */
                power_log(p, "resume display failed rc=%d; will retry", rc);
            }
        } else {
            p->display_prepared = 0;
        }
    }
    p->sleep_allowed = 0;
    p->sleep_ok_ms = 0;
    /* A power-key/touch wake may reach power_wake_restore() before the main
     * loop notices the boottime gap.  If prepare_suspend() ran, this was a
     * real mem resume: run USB recovery here rather than only in
     * power_notify_resume(). */
    if (was_prepared && p->hooks.recover_usb) p->hooks.recover_usb(p->hooks.ctx);
    power_log(p, "sleep gate closed: %s", why ? why : "-");
}

static void enter_dim(Power *p, uint64_t now, const char *reason) {
    bl_save(p);
    if (p->bl_valid) {
        int low = dim_level(p);
        bl_apply(p, low);
        power_log(p, "backlight=%d", low);
    }
    ui_refresh(p, 1000);
    p->now_ms = now;
    publish_state(p, POWER_DIM, reason, now);
}

static void enter_screen_off(Power *p, uint64_t now, const char *reason) {
    cpu_policy_release(p, "screen_off");
    p->touch_down = 0;
    p->touch_lock_until_ms = 0;
    bl_save(p);
    bl_fade_to(p, 0, now);
    ui_refresh(p, 0);
    if (p->bl_fade_active) {
        /* Wait for bl_fade_tick() to reach 0 before cutting the panel; the
         * hook used to run here and made the 180 ms ramp invisible. */
        p->panel_off_pending = 1;
    } else {
        if (p->plat && p->plat->backlight_set)
            (void)p->plat->backlight_set(0);
        p->panel_off_pending = 0;
        if (p->hooks.screen_off) p->hooks.screen_off(p->hooks.ctx);
    }
    p->screen_off_ms = now;
    p->cpu_stage_ms = now;
    p->last_xrun_ms = now;
    p->last_xruns = query_xruns(p);
    p->pending_xrun = 0;
    p->now_ms = now;
    power_log(p, "backlight=0");
    publish_state(p, POWER_SCREEN_OFF, reason, now);
}

static void wake_up(Power *p, uint64_t now, const char *reason, int user_input) {
    if (p->state != POWER_DIM && p->state != POWER_SCREEN_OFF) return;
    power_wake_restore(p, reason, 1);
    /* DIM already holds the screen-on lock; only a screen-off stage or a
     * missing lock needs CPU work here. */
    if (p->cpu_active) cpu_policy_release(p, "wake");
    cpu_screen_lock(p, reason);
    p->sleep_ok_ms = 0;
    /* A key/touch can land inside the 180 ms fade-out.  The panel was never
     * powered down, so drop the pending request and fade straight back up. */
    p->panel_off_pending = 0;
    if (p->hooks.screen_on) {
        int rc = p->hooks.screen_on(p->hooks.ctx);
        if (rc != 0) power_log(p, "panel on failed rc=%d", rc);
    }
    /* Wake is immediate: the 180 ms rise read as input lag ("点一下要等一下
     * 才亮").  Dimming down keeps its fade. */
    if (p->bl_valid) {
        bl_apply(p, p->bl_saved);
        p->bl_fade_active = 0;
    }
    ui_refresh(p, POWER_UI_REFRESH_AUTO);
    /* Resume path passes 0: a charger/RTC wake must not cancel the 12 h idle
     * deadline.  It still restarts the dim/off timeout, otherwise the screen
     * would go dark again immediately if the device slept for a long time. */
    p->last_activity_ms = now;
    if (user_input) {
        p->last_input_ms = now;
        p->resume_guard_ms = 0;
    }
    p->now_ms = now;
    if (p->hooks.force_redraw) p->hooks.force_redraw(p->hooks.ctx);
    publish_state(p, POWER_ACTIVE, reason, now);
    power_log(p, "wake backlight=%d", p->bl_valid ? p->bl_saved : -1);
}

int power_suspend_armed(const Power *p) {
    return p && (p->alarm_armed || p->sleep_allowed || p->display_prepared); }

int power_inhibit_mem(Power *p, const char *tag) {
    if (!p || !tag || !tag[0]) return -1;
    size_t n = sizeof(p->mem_inhibitors) / sizeof(p->mem_inhibitors[0]);
    int free_idx = -1;
    for (size_t i = 0; i < n; i++) {
        if (p->mem_inhibitors[i].count > 0 &&
            strcmp(p->mem_inhibitors[i].tag, tag) == 0) {
            p->mem_inhibitors[i].count++;
            return 0;
        }
        if (p->mem_inhibitors[i].count == 0 && free_idx < 0)
            free_idx = (int)i;
    }
    if (free_idx < 0) return -1;
    snprintf(p->mem_inhibitors[free_idx].tag,
             sizeof(p->mem_inhibitors[free_idx].tag), "%s", tag);
    p->mem_inhibitors[free_idx].count = 1;
    power_log(p, "mem inhibitor acquired: %s", p->mem_inhibitors[free_idx].tag);
    return 0;
}

int power_uninhibit_mem(Power *p, const char *tag) {
    if (!p || !tag || !tag[0]) return -1;
    size_t n = sizeof(p->mem_inhibitors) / sizeof(p->mem_inhibitors[0]);
    for (size_t i = 0; i < n; i++) {
        if (p->mem_inhibitors[i].count > 0 &&
            strcmp(p->mem_inhibitors[i].tag, tag) == 0) {
            p->mem_inhibitors[i].count--;
            if (p->mem_inhibitors[i].count == 0) {
                power_log(p, "mem inhibitor released: %s",
                          p->mem_inhibitors[i].tag);
                p->mem_inhibitors[i].tag[0] = '\0';
            }
            return 0;
        }
    }
    return -1;
}

int power_mem_inhibited(const Power *p) {
    if (!p) return 0;
    size_t n = sizeof(p->mem_inhibitors) / sizeof(p->mem_inhibitors[0]);
    for (size_t i = 0; i < n; i++) {
        if (p->mem_inhibitors[i].count > 0) return 1;
    }
    return 0;
}

int power_display_prepared(const Power *p) {
    return p ? p->display_prepared : 0;
}

void power_notify_resume(Power *p, uint64_t boot_ms, uint64_t gap_ms) {
    if (!p) return;
    p->now_ms = boot_ms;
    power_log(p, "resume gap_ms=%llu", (unsigned long long)gap_ms);
    /* On this kernel CLOCK_BOOTTIME is frozen during mem (see daemon.c), so
     * the idle tick cannot see the sleep time.  If the RTC alarm we armed has
     * already fired, this wake *is* the idle deadline: shut down instead of
     * resuming to a dark paused screen (ADR-0034 / PWR-17). */
    if (p->alarm_armed) {
        int64_t now_s = (int64_t)time(NULL);
        if (now_s > 0 && now_s >= p->alarm_deadline_s) {
            power_log(p, "idle deadline reached while asleep (alarm)");
            if (power_request_shutdown(p, 0, "idle_timeout") == 0) return;
        }
    }
    /* Reacquire the lock and disarm autosleep before anything else, otherwise
     * the kernel can re-enter mem while late_resume/EGL is still starting. */
    power_wake_restore(p, "resume", 0);
    if (p->plat && p->plat->request_on) {
        int rc = p->plat->request_on();
        if (rc != 0) power_log(p, "resume request_on failed rc=%d", rc);
    }
    if (p->state == POWER_SHUTTING_DOWN) return;
    if (p->display_prepared) {
        int rc = p->hooks.resume_display
                     ? p->hooks.resume_display(p->hooks.ctx) : 0;
        if (rc == 1) power_log(p, "resume display pending frontend ack");
        else {
            if (rc != 0) power_log(p, "resume display failed rc=%d", rc);
            p->display_prepared = 0;
        }
    }
    /* power_wake_restore() already ran recover_usb when prepare_suspend()
     * had completed; don't spawn a second recovery here. */
    /* Every resume restarts the dim/off timeout (the screen must not go dark
     * immediately after a long sleep) but only a real key/touch resets the
     * 12 h idle deadline.  The 2 s guard lets that key event arrive first. */
    p->resume_ms = boot_ms;
    p->last_activity_ms = boot_ms;
    if (p->state == POWER_DIM || p->state == POWER_SCREEN_OFF) {
        p->resume_guard_ms = boot_ms;
        wake_up(p, boot_ms, "resume", 0);
        return;
    }
    /* Already awake: still restore display state and repaint. */
    if (p->bl_valid) bl_fade_to(p, p->bl_saved, boot_ms);
    ui_refresh(p, POWER_UI_REFRESH_AUTO);
    if (p->hooks.force_redraw) p->hooks.force_redraw(p->hooks.ctx);
    write_state_file(p);
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
/* ------------------------------------------------------------------ */

Power *power_create(const PowerConfig *cfg, const PowerHooks *hooks,
                    const PowerPlatform *platform) {
    Power *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    power_config_defaults(&p->cfg);
    if (cfg) p->cfg = *cfg;
    power_config_clamp(&p->cfg);
    if (hooks) p->hooks = *hooks;
    p->plat = platform;
    p->state = POWER_ACTIVE;
    p->mode = POWER_MODE_LOCAL;
    p->cpu_stage = 0;
    p->batt.capacity = -1;
    p->batt.voltage_uv = -1;
    p->autosleep_ready = (p->plat && p->plat->autosleep_set &&
                          p->plat->wake_lock && p->plat->wake_unlock) ? 1 : 0;
    if (p->cfg.auto_suspend) {
        if (!p->autosleep_ready ||
            !power_lock_acquire(p, "start") ||
            power_autosleep_set(p, 0) != 0) {
            p->autosleep_ready = 0;
            power_log(p, "autosleep disabled at startup");
        }
    } else if (p->autosleep_ready) {
        /* A previous player instance may have died after arming autosleep;
         * never leave it armed when the new config says off. */
        (void)power_autosleep_set(p, 0);
        if (p->plat->wake_unlock)
            (void)p->plat->wake_unlock(POWER_WAKE_LOCK);
    }
    /* The player starts with the panel on; pin the top OPP immediately. */
    cpu_screen_lock(p, "start");
    return p;
}

void power_destroy(Power *p) {
    if (!p) return;
    power_wake_restore(p, "destroy", 1);
    if (p->autosleep_on) (void)power_autosleep_set(p, 0);
    cancel_idle_alarm(p);
    (void)power_lock_release(p, "destroy");
    cpu_policy_release(p, "destroy");
    /* Cover a failed apply that never set cpu_active: the device restore is a
     * no-op unless it actually saved the original values. */
    if (p->plat && p->plat->cpu_restore) p->plat->cpu_restore();
    if (p->state == POWER_DIM || p->state == POWER_SCREEN_OFF) {
        if (p->bl_valid && p->plat && p->plat->backlight_set)
            (void)p->plat->backlight_set(p->bl_saved);
    }
    free(p);
}

void power_set_paths(Power *p, const char *log_path, const char *state_path) {
    if (!p) return;
    p->log_path[0] = 0;
    p->state_path[0] = 0;
    if (log_path) snprintf(p->log_path, sizeof(p->log_path), "%s", log_path);
    if (state_path) snprintf(p->state_path, sizeof(p->state_path), "%s", state_path);
}

void power_set_config(Power *p, const PowerConfig *cfg) {
    if (!p || !cfg) return;
    PowerConfig next = *cfg;
    int was_suspend = p->cfg.auto_suspend;
    int old_backlight = p->cfg.backlight_pct;
    int old_perf = p->cfg.perf_mode;
    power_config_clamp(&next);
    p->cfg = next;
    if (old_backlight != next.backlight_pct) bl_apply_config_pct(p);
    if (old_perf != next.perf_mode) {
        /* Toggling the policy must take effect without a reboot.  Leaving the
         * screen-on lock behind in touch/off mode would silently keep the CPU
         * pinned; entering screen-on mode should lock immediately. */
        if (next.perf_mode == POWER_PERF_SCREEN_ON) {
            if (p->state != POWER_SCREEN_OFF && p->state != POWER_SHUTTING_DOWN)
                cpu_screen_lock(p, "perf_mode");
        } else if (p->cpu_touch_lock || (p->cpu_locked && p->state != POWER_SCREEN_OFF)) {
            cpu_policy_release(p, "perf_mode");
        }
        p->touch_down = 0;
        p->touch_lock_until_ms = 0;
        p->cpu_lock_fail_ms = 0; /* a new policy should retry immediately */
        power_log(p, "perf_mode=%d", next.perf_mode);
    }
    if (was_suspend != next.auto_suspend) {
        p->sleep_ok_ms = 0;
        p->resume_guard_ms = 0;
        if (next.auto_suspend) {
            p->autosleep_ready = (p->plat && p->plat->autosleep_set &&
                                  p->plat->wake_lock && p->plat->wake_unlock) ? 1 : 0;
            if (!p->autosleep_ready ||
                !power_lock_acquire(p, "config_on") ||
                power_autosleep_set(p, 0) != 0) {
                p->autosleep_ready = 0;
                power_log(p, "auto_suspend enabled but autosleep unavailable");
            }
        } else {
            power_wake_restore(p, "config_off", 1);
            (void)power_autosleep_set(p, 0);
            (void)power_lock_release(p, "config_off");
        }
        power_log(p, "auto_suspend=%d%s", next.auto_suspend,
                  next.auto_suspend ? " (PWR-18 gate: hardware unverified)" : "");
    }
    power_log(p, "config dim=%ds off=%ds off_power=%ds shutdown=%ds "
                 "playback_activity=%d auto_suspend=%d perf=%d backlight=%d%% "
                 "vis_fps=%d vis_awake=%d low_batt=%d%%/%dmV/%ds warn=%d%%",
              next.dim_after_s, next.screen_off_after_s,
              next.screen_off_on_power_s, next.auto_shutdown_s,
              next.playback_counts_as_activity, next.auto_suspend,
              next.perf_mode, next.backlight_pct, next.vis_high_fps,
              next.vis_keep_awake,
              next.low_battery_off_pct, next.low_battery_off_mv,
              next.low_battery_off_delay_s, next.low_battery_warn_pct);
    write_state_file(p);
}

void power_apply_display_config(Power *p) {
    if (!p) return;
    bl_save(p);
    bl_apply_config_pct(p);
}

const PowerConfig *power_get_config(const Power *p) { return p ? &p->cfg : NULL; }
PowerState power_state(const Power *p) { return p ? p->state : POWER_ACTIVE; }

int power_fade_active(const Power *p) { return p && p->bl_fade_active; }

int power_battery_read(const Power *p, PowerBattery *out) {
    if (!p || !out) return -1;
    *out = p->batt;
    return out->capacity < 0 && out->voltage_uv < 0 ? -1 : 0;
}
PowerMode power_mode(const Power *p) { return p ? p->mode : POWER_MODE_LOCAL; }
int power_cpu_policy_active(const Power *p) {
    return p ? (p->cpu_active || p->cpu_locked) : 0;
}
const PowerCpuPolicy *power_cpu_policy(const Power *p) { return p ? &p->cpu_policy : NULL; }
const PowerBattery *power_battery(const Power *p) { return p ? &p->batt : NULL; }

void power_note_mode(Power *p, PowerMode mode) {
    if (!p || p->mode == mode) return;
    if (mode != POWER_MODE_LOCAL && (p->sleep_allowed || p->display_prepared))
        power_wake_restore(p, "mode_change", 1);
    p->mode = mode;
    power_log(p, "mode=%s", mode == POWER_MODE_LOCAL ? "local" : "external");
    if (mode != POWER_MODE_LOCAL && p->cpu_active) {
        cpu_policy_release(p, "mode_change");
        if (p->state != POWER_SCREEN_OFF) cpu_screen_lock(p, "mode_change");
    }
    write_state_file(p);
}

/* ------------------------------------------------------------------ */
/* events                                                              */
/* ------------------------------------------------------------------ */

void power_resume_display_done(Power *p) {
    if (!p) return;
    int was_prepared = p->display_prepared;
    p->display_prepared = 0;
    /* The backlight was masked while the presenter was rebuilt; restore the
     * user's saved level (not a hard-coded 100%) now that the display is
     * usable.  When the panel is genuinely off, wake_up()/the next screen-on
     * applies it instead. */
    if (was_prepared && p->bl_valid && p->state != POWER_SCREEN_OFF) {
        p->bl_fade_active = 0;
        bl_apply(p, p->bl_saved);
    }
}

int power_resume_input_guard(const Power *p, uint64_t boot_ms) {
    if (!p || !p->resume_guard_ms) return 0;
    if (boot_ms < p->resume_guard_ms) return 0;
    return boot_ms - p->resume_guard_ms < SLEEP_RESUME_GUARD_MS;
}

void power_note_input(Power *p, PowerInputKind kind, uint64_t boot_ms) {
    if (!p) return;
    /* Screen-off touch is intentionally inert: only the power key and the
     * media/volume keys may wake the panel.  Do not refresh the idle timers or
     * close the autosleep gate on a pocket/fabric touch. */
    if (p->state == POWER_SCREEN_OFF && kind == POWER_INPUT_TOUCH) {
        power_log(p, "screen-off touch ignored");
        return;
    }
    power_wake_restore(p, "input", 1);
    p->last_input_ms = boot_ms;
    p->last_activity_ms = boot_ms;
    p->resume_guard_ms = 0;
    p->now_ms = boot_ms;
    if (p->state == POWER_DIM || p->state == POWER_SCREEN_OFF)
        wake_up(p, boot_ms, kind == POWER_INPUT_TOUCH ? "touch" : "input", 1);
    write_state_file(p);
}

void power_note_silent_input(Power *p, uint64_t boot_ms) {
    if (!p) return;
    power_wake_restore(p, "silent_input", 1);
    p->last_input_ms = boot_ms;
    p->last_activity_ms = boot_ms;
    p->resume_guard_ms = 0;
    p->now_ms = boot_ms;
    write_state_file(p);
}

void power_note_touch(Power *p, int down, uint64_t boot_ms) {
    if (!p) return;
    p->now_ms = boot_ms;
    if (p->state == POWER_SCREEN_OFF || p->state == POWER_SHUTTING_DOWN) {
        p->touch_down = 0;
        p->touch_lock_until_ms = 0;
        return;
    }
    if (down) {
        p->touch_down = 1;
        if (p->cfg.perf_mode == POWER_PERF_TOUCH) {
            cpu_touch_lock(p, "touch_down");
            write_state_file(p);
        }
    } else {
        p->touch_down = 0;
        if (p->cfg.perf_mode == POWER_PERF_TOUCH && p->cpu_touch_lock) {
            p->touch_lock_until_ms = boot_ms + POWER_PERF_TOUCH_HOLD_MS;
            write_state_file(p);
        }
    }
}

void power_power_key(Power *p, int pressed, uint64_t boot_ms) {
    if (!p) return;
    if (pressed) {
        PowerState before = p->state;
        power_wake_restore(p, "power_key", 1);
        /* The press that woke the device from mem must not also turn the
         * screen off on release, nor open the long-press dialog.  Swallow it
         * and let the next press act normally (ADR-0034 §6). */
        if (p->resume_guard_ms && boot_ms >= p->resume_guard_ms &&
            boot_ms - p->resume_guard_ms < SLEEP_RESUME_GUARD_MS) {
            p->key_down = 1;
            p->key_down_ms = boot_ms;
            p->key_long_fired = 1;
            p->key_woke = 1;
            p->last_input_ms = boot_ms;
            p->last_activity_ms = boot_ms;
            p->now_ms = boot_ms;
            power_log(p, "resume key press swallowed");
            write_state_file(p);
            return;
        }
        p->key_down = 1;
        p->key_down_ms = boot_ms;
        p->key_long_fired = 0;
        p->key_woke = 0;
        p->last_input_ms = boot_ms;
        p->last_activity_ms = boot_ms;
        p->now_ms = boot_ms;
        if (before == POWER_SCREEN_OFF) {
            p->key_woke = 1;
            wake_up(p, boot_ms, "power_key", 1);
        }
        /* DIM stays dim: a short power press turns the screen off, it is not a
         * wake (power-management.md §4.4). */
        write_state_file(p);
        return;
    }

    if (!p->key_down) return;
    p->key_down = 0;
    p->now_ms = boot_ms;
    if (p->key_woke && p->key_long_fired) {
        p->resume_guard_ms = 0;
        return;
    }
    if (p->state == POWER_DIALOG) {
        /* The press that opened the dialog must not close it on release; a new
         * short press (key_long_fired == 0) cancels it. */
        if (!p->key_long_fired) {
            if (p->hooks.hide_shutdown_dialog)
                p->hooks.hide_shutdown_dialog(p->hooks.ctx);
            p->last_input_ms = boot_ms;
            p->last_activity_ms = boot_ms;
            publish_state(p, POWER_ACTIVE, "dialog_cancel", boot_ms);
        }
        return;
    }
    if (p->key_long_fired) return;
    if (p->key_woke) return;
    if (p->state == POWER_ACTIVE || p->state == POWER_DIM) {
        p->last_input_ms = boot_ms;
        p->last_activity_ms = boot_ms;
        enter_screen_off(p, boot_ms, "power_key");
    }
}

void power_dialog_closed(Power *p, uint64_t boot_ms) {
    if (!p || p->state != POWER_DIALOG) return;
    p->last_input_ms = boot_ms;
    p->last_activity_ms = boot_ms;
    p->now_ms = boot_ms;
    publish_state(p, POWER_ACTIVE, "dialog_cancel", boot_ms);
    cpu_screen_lock(p, "dialog_cancel");
}

int power_request_shutdown(Power *p, int reboot, const char *reason) {
    if (!p) return -1;
    if (p->state == POWER_SHUTTING_DOWN) return 0;
    power_wake_restore(p, "shutdown", 1);
    (void)power_autosleep_set(p, 0);
    cancel_idle_alarm(p);
    if (p->hooks.hide_shutdown_dialog)
        p->hooks.hide_shutdown_dialog(p->hooks.ctx);
    cpu_policy_release(p, "shutdown");
    publish_state(p, POWER_SHUTTING_DOWN, reason ? reason : "request", p->now_ms);
    power_log(p, "shutdown reboot=%d reason=%s", reboot, reason ? reason : "-");
    if (p->hooks.prepare_shutdown)
        p->hooks.prepare_shutdown(p->hooks.ctx, reboot);
    int rc = -1;
    if (p->plat && p->plat->shutdown) rc = p->plat->shutdown(reboot);
    if (rc == 0) {
        /* The platform took over: the device exec'd poweroff/reboot (it never
         * returns), the sim put up its "powered off" screen.  Stay in
         * SHUTTING_DOWN instead of pretending the request failed. */
        power_log(p, "shutdown accepted by platform");
        return 0;
    }
    /* Nothing took over: log it and go back to ACTIVE. */
    power_log(p, "shutdown failed rc=%d", rc);
    /* Do not retry every tick on failure: restart the idle window. */
    p->last_input_ms = p->now_ms;
    p->last_activity_ms = p->now_ms;
    publish_state(p, POWER_ACTIVE, "shutdown_failed", p->now_ms);
    cpu_screen_lock(p, "shutdown_failed");
    return rc;
}

static void open_shutdown_dialog(Power *p) {
    if (p->state == POWER_DIALOG) return;
    /* A long press is a user action: come out of DIM (or a screen-off state
     * reachable without a wake) so the dialog is readable. */
    if (p->state == POWER_DIM || p->state == POWER_SCREEN_OFF)
        wake_up(p, p->now_ms, "power_key", 1);
    power_log(p, "power key long press -> dialog");
    publish_state(p, POWER_DIALOG, "long_press", p->now_ms);
    if (p->hooks.show_shutdown_dialog)
        p->hooks.show_shutdown_dialog(p->hooks.ctx);
}

/* ------------------------------------------------------------------ */
/* low battery                                                        */
/* ------------------------------------------------------------------ */

static void low_battery_warn(Power *p, const PowerBattery *b) {
    if (p->low_warned) return;
    p->low_warned = 1;
    int mv = b->voltage_uv >= 0 ? b->voltage_uv / 1000 : -1;
    power_log(p, "low battery warning capacity=%d%% voltage=%dmV",
              b->capacity, mv);
    if (p->hooks.low_battery_warn)
        p->hooks.low_battery_warn(p->hooks.ctx, b,
                                  p->cfg.low_battery_off_delay_s);
}

static void low_battery_cancel(Power *p, const char *reason) {
    if (!p->low_warned) return;
    p->low_warned = 0;
    if (p->hooks.low_battery_cancel)
        p->hooks.low_battery_cancel(p->hooks.ctx);
    power_log(p, "low battery warning cleared reason=%s", reason ? reason : "-");
}

/* Poll the battery at BATT_POLL_MS.  capacity and voltage are independent
 * cutoffs: whichever is configured and reaches its threshold starts the same
 * countdown.  Charging/external power cancels it, matching Sony's app which
 * only forces shutdown when AC is offline. */
static void battery_poll(Power *p, uint64_t now) {
    if (!p->plat || !p->plat->battery_read) return;
    if (p->batt_next_ms && now < p->batt_next_ms) return;
    p->batt_next_ms = now + BATT_POLL_MS;

    PowerBattery b;
    memset(&b, 0, sizeof(b));
    b.capacity = -1;
    b.voltage_uv = -1;
    if (p->plat->battery_read(&b) != 0) return;
    p->batt = b;

    if (!b.present) {
        p->low_since_ms = 0;
        low_battery_cancel(p, "no_battery");
        return;
    }
    if (b.charging || b.external_power) {
        p->low_since_ms = 0;
        low_battery_cancel(p, "external_power");
        return;
    }

    int mv = b.voltage_uv >= 0 ? b.voltage_uv / 1000 : -1;
    int low = 0;
    if (p->cfg.low_battery_off_pct > 0 && b.capacity >= 0 &&
        b.capacity <= p->cfg.low_battery_off_pct)
        low = 1;
    if (p->cfg.low_battery_off_mv > 0 && mv >= 0 &&
        mv <= p->cfg.low_battery_off_mv)
        low = 1;

    if (low) {
        if (!p->low_since_ms) {
            p->low_since_ms = now;
            power_log(p, "low battery: capacity=%d%% voltage=%dmV, "
                         "shutdown in %ds", b.capacity, mv,
                      p->cfg.low_battery_off_delay_s);
            /* The voltage cutoff can fire while capacity still looks high
             * (gauge error, cold cell, load sag); warn in that case too --
             * unless the user disabled warnings with warn_pct=0. */
            if (p->cfg.low_battery_warn_pct > 0)
                low_battery_warn(p, &b);
        }
        if (now - p->low_since_ms >=
            (uint64_t)p->cfg.low_battery_off_delay_s * 1000u) {
            power_log(p, "low battery cutoff capacity=%d%% voltage=%dmV",
                      b.capacity, mv);
            p->low_since_ms = 0;
            if (power_request_shutdown(p, 0, "low_battery") != 0)
                p->batt_next_ms = now + 30000u; /* retry in 30 s */
            return;
        }
    } else {
        p->low_since_ms = 0;
    }

    if (p->cfg.low_battery_warn_pct > 0 && b.capacity >= 0 &&
        b.capacity <= p->cfg.low_battery_warn_pct) {
        low_battery_warn(p, &b);
    } else if (p->low_warned && p->low_since_ms == 0 &&
               b.capacity > p->cfg.low_battery_warn_pct + 3) {
        low_battery_cancel(p, "capacity_recovered");
    }
}

/* ------------------------------------------------------------------ */
/* autosleep gate (ADR-0034)                                           */
/* ------------------------------------------------------------------ */

static int sleep_low_pct(const Power *p) {
    /* battd freezes in mem, so the last few percent must stay awake for the
     * userspace low-battery cutoff.  A disabled warning still leaves 10 %. */
    return p->cfg.low_battery_warn_pct > 0 ? p->cfg.low_battery_warn_pct : 10;
}

static int sleep_blocked(Power *p, uint64_t now, const char **why) {
    (void)now;
    if (!p->cfg.auto_suspend) { *why = "disabled"; return 1; }
    if (!p->autosleep_ready) { *why = "no_autosleep"; return 1; }
    if (p->state != POWER_SCREEN_OFF) { *why = "not_screen_off"; return 1; }
    if (p->playing) { *why = "playing"; return 1; }
    if (p->mode != POWER_MODE_LOCAL) { *why = "external_mode"; return 1; }
    if (p->hooks.busy && p->hooks.busy(p->hooks.ctx)) {
        *why = "library_busy";
        return 1;
    }
    for (size_t i = 0; i < sizeof(p->mem_inhibitors) / sizeof(p->mem_inhibitors[0]); i++) {
        if (p->mem_inhibitors[i].count > 0) {
            *why = p->mem_inhibitors[i].tag;
            return 1;
        }
    }
    if (p->low_since_ms) { *why = "low_battery_countdown"; return 1; }
    if (p->batt.capacity >= 0 && p->batt.capacity <= sleep_low_pct(p)) {
        *why = "low_battery";
        return 1;
    }
    if (p->batt.charging || p->batt.external_power) {
        *why = "external_power";
        return 1;
    }
    if (p->cfg.auto_shutdown_s > 0 &&
        (!p->plat || !p->plat->alarm_arm || !p->plat->alarm_cancel)) {
        *why = "no_rtc_alarm";
        return 1;
    }
    return 0;
}

/* 1 = armed, 0 = idle deadline already reached, -1 = alarm unavailable. */
static int arm_idle_alarm(Power *p, uint64_t now) {
    if (p->cfg.auto_shutdown_s <= 0) return 1;
    uint64_t limit = (uint64_t)p->cfg.auto_shutdown_s * 1000u;
    uint64_t elapsed = now >= p->last_input_ms ? now - p->last_input_ms : 0;
    if (elapsed >= limit) return 0;
    uint64_t remain_s = (limit - elapsed + 999u) / 1000u;
    int64_t now_s = (int64_t)time(NULL);
    if (now_s <= 0) return -1;
    int64_t epoch = now_s + (int64_t)remain_s;
    if (!p->plat || !p->plat->alarm_arm) return -1;
    if (p->plat->alarm_arm(epoch) != 0) return -1;
    p->alarm_armed = 1;
    p->alarm_deadline_s = epoch;
    power_log(p, "idle alarm armed epoch=%lld in %llus",
              (long long)epoch, (unsigned long long)remain_s);
    return 1;
}

static void cancel_idle_alarm(Power *p) {
    if (!p->alarm_armed) return;
    if (p->plat && p->plat->alarm_cancel) {
        int rc = p->plat->alarm_cancel();
        if (rc != 0) {   /* keep armed so a later wake retries (P1-10) */
            power_log(p, "idle alarm cancel failed rc=%d (will retry)", rc); return; }
    }
    p->alarm_armed = 0;
}

/* Replaces the explicit mem write.  We keep the lock while the player is
 * active/blocked; when everything is idle for 10 s we arm the alarm, prepare
 * audio/EGL, arm autosleep and release the lock.  From then on the kernel owns
 * the entry decision; a pending wakeup simply keeps it awake instead of the
 * destructive early-suspend/late-resume abort. */
static void power_update_sleep(Power *p, uint64_t now) {
    const char *why = NULL;
    if (!p->cfg.auto_suspend || !p->autosleep_ready) {
        if (p->sleep_allowed || p->display_prepared)
            power_wake_restore(p, "disabled", 1);
        return;
    }
    /* The app vetoed the last arm (see prepare_suspend); don't spam retries
     * or pretend to sleep, just stay awake until the backoff expires. */
    if (p->sleep_veto_until && now < p->sleep_veto_until) {
        if (p->sleep_allowed || p->display_prepared)
            power_wake_restore(p, "veto", 1);
        return;
    }
    if (sleep_blocked(p, now, &why)) {
        if (p->sleep_allowed || p->display_prepared) {
            power_wake_restore(p, why, 1);
        } else {
            (void)power_lock_acquire(p, why);
        }
        if (p->sleep_ok_ms) {
            p->sleep_ok_ms = 0;
            power_log(p, "sleep hold: %s", why);
        }
        return;
    }
    if (p->sleep_allowed) return;
    if (!p->sleep_ok_ms) {
        p->sleep_ok_ms = now;
        power_log(p, "sleep eligible, %us grace",
                  (unsigned)(SLEEP_GRACE_MS / 1000u));
        return;
    }
    if (now - p->sleep_ok_ms < SLEEP_GRACE_MS) return;

    /* Fresh charger/battery sample right before arming: the 5 s poll can
     * otherwise miss a charger that was just plugged in. */
    if (p->plat && p->plat->battery_read) {
        p->batt_next_ms = 0;
        battery_poll(p, now);
        if (p->state == POWER_SHUTTING_DOWN) return;
        if (sleep_blocked(p, now, &why)) {
            p->sleep_ok_ms = 0;
            power_log(p, "sleep hold: %s", why);
            return;
        }
    }

    int arm = arm_idle_alarm(p, now);
    if (arm == 0) {
        power_log(p, "idle deadline reached before sleep");
        power_request_shutdown(p, 0, "idle_timeout");
        return;
    }
    if (arm < 0) {
        p->sleep_ok_ms = 0;
        power_log(p, "sleep held: idle alarm unavailable");
        return;
    }

    if (!power_lock_acquire(p, "sleep")) {
        p->sleep_ok_ms = 0;
        return;
    }
    /* Order matters: the autosleep work runs as soon as the sysfs store
     * returns and MTK's autosleep silently aborts if any wakeup source is
     * still active — including our own `musicos_power`.  Prepare the display
     * and drop the lock first, then arm; with autosleep still 0 the system
     * cannot suspend in between, and the work sees a clean source list.
     * The app may veto (a Bluetooth peer would lose its link): keep the
     * lock, stay awake and retry after SLEEP_VETO_MS instead of pretending
     * to be armed. */
    if (p->hooks.prepare_suspend && p->hooks.prepare_suspend(p->hooks.ctx) != 0) {
        (void)power_autosleep_set(p, 0);
        p->sleep_ok_ms = 0;
        p->sleep_veto_until = now + SLEEP_VETO_MS;
        power_log(p, "sleep vetoed, retry in %us",
                  (unsigned)(SLEEP_VETO_MS / 1000u));
        return;
    }
    p->display_prepared = 1;
    if (!power_lock_release(p, "autosleep")) {
        (void)power_autosleep_set(p, 0);
        if (p->display_prepared && p->hooks.resume_display) {
            if (p->hooks.resume_display(p->hooks.ctx) == 0)
                power_resume_display_done(p);
        } else {
            p->display_prepared = 0;
        }
        p->sleep_ok_ms = 0;
        power_log(p, "sleep held: wake lock release failed");
        return;
    }
    if (power_autosleep_set(p, 1) != 0) {
        /* Re-take the lock: a half-armed state would leave the device with
         * no wake lock and the display already released. */
        (void)power_lock_acquire(p, "sleep");
        if (p->display_prepared && p->hooks.resume_display) {
            if (p->hooks.resume_display(p->hooks.ctx) == 0)
                power_resume_display_done(p);
        } else {
            p->display_prepared = 0;
        }
        p->sleep_ok_ms = 0;
        power_log(p, "sleep held: autosleep arm failed");
        return;
    }
    p->sleep_ok_ms = 0;
    p->sleep_allowed = 1;
    power_log(p, "autosleep armed, wake lock released alarm=%lld",
              (long long)(p->alarm_armed ? p->alarm_deadline_s : 0));
}

/* ------------------------------------------------------------------ */
/* tick                                                                */
/* ------------------------------------------------------------------ */

void power_tick(Power *p, uint64_t boot_ms) {
    if (!p) return;
    p->now_ms = boot_ms;
    /* Touch performance mode releases only after the finger lifts and the
     * hold window expires.  A stationary finger produces no more events, so
     * the deadline is evaluated here rather than in the input callback. */
    if (p->cpu_touch_lock && !p->touch_down && p->touch_lock_until_ms &&
        boot_ms >= p->touch_lock_until_ms) {
        cpu_touch_release(p, "touch_idle");
        write_state_file(p);
    }
    bl_fade_tick(p, boot_ms);
    /* Startup counts as user activity, so use the first tick as the idle
     * origin instead of boot_ms == 0. */
    if (p->last_input_ms == 0) {
        p->last_input_ms = boot_ms;
        p->last_activity_ms = boot_ms;
    }
    if (p->last_activity_ms == 0) p->last_activity_ms = boot_ms;
    if (p->state != POWER_SHUTTING_DOWN) {
        battery_poll(p, boot_ms);
        if (p->state == POWER_SHUTTING_DOWN) return;
    }
    {
        int was_playing = p->playing;
        p->playing = query_playing(p);
        p->paused = query_paused(p);
        /* Pause/end-of-queue itself starts the idle countdown: the track
         * stopped now, not at the last user input (power-management.md §4.5). */
        if (was_playing && !p->playing) {
            p->last_input_ms = boot_ms;
            p->last_activity_ms = boot_ms;
        }
    }

    /* A resume only restarts the dim/off timeout; the idle deadline is kept so
     * an RTC alarm can still power off.  Wait 2 s for the wake key/touch. */
    int resume_guard = 0;
    if (p->resume_ms) {
        if (boot_ms < p->resume_ms ||
            boot_ms - p->resume_ms < SLEEP_RESUME_GUARD_MS)
            resume_guard = 1;
        else
            p->resume_ms = 0;
    }
    if (p->resume_guard_ms && boot_ms >= p->resume_guard_ms &&
        boot_ms - p->resume_guard_ms >= SLEEP_RESUME_GUARD_MS)
        p->resume_guard_ms = 0;

    /* Long press detection lives here so no timer thread is needed. */
    if (p->key_down && !p->key_long_fired &&
        p->state != POWER_DIALOG && p->state != POWER_SHUTTING_DOWN &&
        boot_ms - p->key_down_ms >= (uint64_t)p->cfg.long_press_ms) {
        p->key_long_fired = 1;
        open_shutdown_dialog(p);
    }

    /* Playback as "activity" pauses the idle deadline only; it must not keep
     * the screen awake (that is what dim/off timeouts are for). */
    if (p->cfg.playback_counts_as_activity && p->playing)
        p->last_input_ms = boot_ms;

    /* The visualizer can opt out of dim/off while it is full-screen.  This
     * only moves the screen-idle origin; the 12 h idle-shutdown clock and a
     * manual power-key screen-off are unchanged. */
    if (p->hooks.keep_screen_on && p->hooks.keep_screen_on(p->hooks.ctx))
        p->last_activity_ms = boot_ms;

    /* Screen-on CPU lock: also retries after a transient sysfs failure. */
    if (p->state == POWER_ACTIVE || p->state == POWER_DIM ||
        p->state == POWER_DIALOG)
        cpu_screen_lock(p, "screen_on");

    if (p->state == POWER_DIALOG || p->state == POWER_SHUTTING_DOWN) {
        write_state_file_throttled(p);
        return;
    }

    /* Idle shutdown: awake / dim / screen-off-not-playing all count. */
    if (!resume_guard && p->cfg.auto_shutdown_s > 0 &&
        p->mode == POWER_MODE_LOCAL) {
        uint64_t limit = (uint64_t)p->cfg.auto_shutdown_s * 1000u;
        if (boot_ms - p->last_input_ms >= limit) {
            power_log(p, "idle shutdown: no input for %us",
                      (unsigned)((boot_ms - p->last_input_ms) / 1000u));
            power_request_shutdown(p, 0, "idle_timeout");
            return;
        }
    }

    uint64_t since = boot_ms - p->last_activity_ms;
    int scale = p->cfg.idle_scale > 0 ? p->cfg.idle_scale : 100;
    uint64_t dim_ms = (uint64_t)p->cfg.dim_after_s * 1000u * 100u /
                      (uint64_t)scale;
    int on_power = p->batt.charging || p->batt.external_power;
    int off_timeout = on_power ? p->cfg.screen_off_on_power_s
                               : p->cfg.screen_off_after_s;
    uint64_t off_ms = (uint64_t)off_timeout * 1000u * 100u / (uint64_t)scale;

    if (p->state == POWER_ACTIVE) {
        if (p->cfg.dim_after_s > 0 && since >= dim_ms) {
            enter_dim(p, boot_ms, "dim_timeout");
        } else if (off_timeout > 0 && since >= off_ms) {
            enter_screen_off(p, boot_ms,
                             on_power ? "screen_off_on_power_timeout"
                                      : "screen_off_timeout");
        }
    } else if (p->state == POWER_DIM) {
        if (off_timeout > 0 && since >= off_ms)
            enter_screen_off(p, boot_ms,
                             on_power ? "screen_off_on_power_timeout"
                                      : "screen_off_timeout");
    }

    if (p->state != POWER_SCREEN_OFF) {
        if (p->sleep_allowed || p->display_prepared || p->autosleep_on)
            power_wake_restore(p, "screen_on", 1);
        p->sleep_ok_ms = 0;
        write_state_file_throttled(p);
        return;
    }

    /* Screen-off playback policy.  External modes (USB DAC/BT) keep the full
     * CPU: stutter there is worse than the saved milliamps. */
    if (p->playing && p->mode == POWER_MODE_LOCAL) {
        if (!p->cpu_active && boot_ms - p->screen_off_ms >= CPU_DELAY_MS &&
            (p->cpu_fail_ms == 0 || boot_ms - p->cpu_fail_ms >= CPU_HOLD_MS))
            cpu_policy_apply(p, 0, boot_ms);
        if (p->cpu_active && boot_ms - p->last_xrun_ms >= CPU_XRUN_POLL_MS) {
            unsigned xruns = query_xruns(p);
            if (xruns > p->last_xruns) {
                p->pending_xrun = 1;
                p->last_xruns = xruns;
            }
            p->last_xrun_ms = boot_ms;
            if (p->pending_xrun && boot_ms - p->cpu_stage_ms >= CPU_HOLD_MS) {
                if (p->cpu_stage + 1 < POWER_CPU_STAGES) {
                    power_log(p, "xrun escalation after %u xruns", xruns);
                    cpu_policy_apply(p, p->cpu_stage + 1, boot_ms);
                } else {
                    power_log(p, "xrun at top stage (%u xruns), keeping playback", xruns);
                    p->pending_xrun = 0;
                }
            }
        }
    } else {
        cpu_policy_release(p, p->playing ? "mode_blocked"
                                         : (p->paused ? "audio_paused" : "audio_stopped"));
    }

    /* Screen off + paused + battery + no blocker: arm autosleep and release
     * the wake lock (ADR-0034).  The kernel decides when to enter mem. */
    power_update_sleep(p, boot_ms);
    write_state_file_throttled(p);
}

/* ------------------------------------------------------------------ */
/* diagnostics                                                         */
/* ------------------------------------------------------------------ */

void power_status_line(const Power *p, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    if (!p) {
        snprintf(buf, cap, "power=unavailable");
        return;
    }
    unsigned long long idle_s =
        (p->now_ms >= p->last_input_ms ? p->now_ms - p->last_input_ms : 0) / 1000u;
    unsigned long long screen_idle_s =
        (p->now_ms >= p->last_activity_ms ? p->now_ms - p->last_activity_ms : 0) / 1000u;
    snprintf(buf, cap,
             "state=%s idle=%llus screen_idle=%llus playing=%d paused=%d mode=%s "
             "dim=%ds off=%ds off_power=%ds shutdown=%ds playback_activity=%d auto_suspend=%d "
             "perf=%d touch=%d backlight=%d%% vis_fps=%d vis_awake=%d "
             "low_batt=%d%%/%dmV warn=%d%% batt=%d%%/%dmV%s "
             "cpu_stage=%d max_khz=%d cpu1_online=%d cpu_lock=%d xruns=%u "
             "autosleep=%s wlock=%d sleep=%d alarm=%lld",
             power_state_name(p->state), idle_s, screen_idle_s,
             p->playing, p->paused,
             p->mode == POWER_MODE_LOCAL ? "local" : "external",
             p->cfg.dim_after_s, p->cfg.screen_off_after_s,
             p->cfg.screen_off_on_power_s,
             p->cfg.auto_shutdown_s, p->cfg.playback_counts_as_activity,
             p->cfg.auto_suspend, p->cfg.perf_mode, p->cpu_touch_lock,
             p->cfg.backlight_pct, p->cfg.vis_high_fps,
             p->cfg.vis_keep_awake,
             p->cfg.low_battery_off_pct, p->cfg.low_battery_off_mv,
             p->cfg.low_battery_warn_pct, p->batt.capacity,
             p->batt.voltage_uv >= 0 ? p->batt.voltage_uv / 1000 : -1,
             (p->batt.charging || p->batt.external_power) ? "/ext" : "",
             p->cpu_active ? p->cpu_stage : -1,
             (p->cpu_active || p->cpu_locked) ? p->cpu_policy.max_khz : 0,
             p->cpu_active ? p->cpu_policy.cpu1_online : -1,
             p->cpu_locked,
             p->last_xruns,
             !p->autosleep_ready ? "unavailable" : (p->autosleep_on ? "mem" : "off"),
             p->wake_lock_held, p->sleep_allowed,
             (long long)(p->alarm_armed ? p->alarm_deadline_s : 0));
}
