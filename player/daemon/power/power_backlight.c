/* power_backlight.c - backlight level, fade and dim math.
 *
 * Split out of power.c (A10 ratchet).  No sysfs here: every write goes through
 * PowerPlatform->backlight_set so power_test can drive it with a fake panel.
 */
#define _GNU_SOURCE
#include "power_internal.h"

#include <stddef.h>

void bl_apply(Power *p, int value) {
    if (!p) return;
    p->bl_cur = value;
    /* A mem resume sets display_prepared until the frontend has rebuilt its
     * presenter and acknowledged it.  The wake path re-applies bl_saved right
     * after screen_on; masking non-zero writes here keeps the panel dark for
     * that window, and power_resume_display_done() applies bl_saved once the
     * display is actually ready.  Without this the backlight came on while
     * the GPU still held the dead pre-suspend EGL context. */
    if (p->display_prepared && value != 0) return;
    if (p->plat && p->plat->backlight_set)
        (void)p->plat->backlight_set(value);
}

void bl_save(Power *p) {
    int value = 0, max = 0;
    if (p->bl_valid) return;
    if (p->plat && p->plat->backlight_get &&
        p->plat->backlight_get(&value, &max) == 0 && max > 0) {
        p->bl_max = max;
        p->bl_saved = value > 0 ? value : max;
        p->bl_cur = value;
        p->bl_valid = 1;
    }
}

/* Apply the user's active brightness without waking a dimmed/off panel. */
void bl_apply_config_pct(Power *p) {
    if (!p || !p->bl_valid) return;
    int target = p->bl_max * p->cfg.backlight_pct / 100;
    if (target < 1) target = 1;
    if (target > p->bl_max) target = p->bl_max;
    p->bl_saved = target;
    if (p->state == POWER_ACTIVE) {
        p->bl_fade_active = 0;
        bl_apply(p, target);
    }
}

/* Short, non-blocking backlight ramp.  The tick is driven by power_tick(), so
 * no extra thread/timer is needed and suspend still sees the final value. */
#define BL_FADE_MS 180

void bl_fade_to(Power *p, int target, uint64_t now) {
    if (!p || !p->bl_valid) return;
    if (target < 0) target = 0;
    if (target > p->bl_max) target = p->bl_max;
    p->bl_fade_from = p->bl_cur;
    p->bl_fade_to = target;
    p->bl_fade_ms = now;
    p->bl_fade_active = 1;
    if (p->bl_cur == target) p->bl_fade_active = 0;
}

void bl_fade_tick(Power *p, uint64_t now) {
    if (!p || !p->bl_fade_active) return;
    uint64_t elapsed = now >= p->bl_fade_ms ? now - p->bl_fade_ms : 0;
    if (elapsed >= BL_FADE_MS) {
        bl_apply(p, p->bl_fade_to);
        p->bl_fade_active = 0;
        /* The panel may only be powered down after the screen is black.  A
         * wake that landed mid-fade cleared the flag and keeps the panel on. */
        if (p->panel_off_pending) {
            p->panel_off_pending = 0;
            if (p->state == POWER_SCREEN_OFF && p->hooks.screen_off)
                p->hooks.screen_off(p->hooks.ctx);
        }
        return;
    }
    int v = p->bl_fade_from +
            (p->bl_fade_to - p->bl_fade_from) * (int)elapsed / BL_FADE_MS;
    if (v != p->bl_cur) bl_apply(p, v);
}

int dim_level(const Power *p) {
    int v = p->bl_saved * 25 / 100;
    int floorv = p->bl_max / 8;
    if (floorv < 16) floorv = 16;
    if (v < floorv) v = floorv;
    /* A user-selected 10% panel must not become brighter when it dims. */
    if (v > p->bl_saved) v = p->bl_saved;
    if (v > p->bl_max) v = p->bl_max;
    return v;
}
