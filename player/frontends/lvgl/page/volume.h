/* page_volume.h - the fullscreen volume popup (ADR-0091 D7).
 *
 * The status-bar volume button opens a page below the status bar: the volume as
 * a large number and a vertical scale, the output level meter, plus the two mix source faders and the overload
 * lamp while a mix session is active.  State only - no interaction prose.
 *
 * Focus model: the focused fader is the bright one and the hardware volume
 * keys adjust it via volume_pop_key(); closed, the keys mean "master".
 */
#ifndef PLAYER_PAGE_VOLUME_H
#define PLAYER_PAGE_VOLUME_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct VolumePop VolumePop;

typedef struct {
    /* Current master value, 0..120, as held by the player (DAC raw index). */
    int (*get)(void *ctx);
    /* Called when the master slider moves. */
    void (*set)(void *ctx, int value);
    /* Hardware volume key step for the master fader (the player owns the
     * step setting); dir is +1/-1. */
    void (*adjust)(void *ctx, int dir);
    /* Source faders as Q20 multipliers (D4: unity = 1<<20, default unity/2). */
    int  (*fader_get)(void *ctx, int source);
    void (*fader_set)(void *ctx, int source, int gain_q20);
    /* 1 while a mix session owns the output (source rows visible). */
    int  (*mix_active)(void *ctx);
    /* Current loudness trim in 0.01 dB (0 = off/none), and its toggle.
     * trim_db_x100 is the local track trim; ext_trim_db_x100 is the external
     * route's trim (the two rows show different numbers, review P2). */
    int  (*trim_db_x100)(void *ctx);
    int  (*ext_trim_db_x100)(void *ctx);
    int  (*loudness_on)(void *ctx);
    void (*toggle_loudness)(void *ctx);
    /* Output level 0..100 ((dBFS+60)/60) and the overload latch. */
    int  (*get_level)(void *ctx);
    int  (*clip_take)(void *ctx);
    /* External source name for the row label ("BT 接收" / "USB DAC"). */
    const char *(*ext_name)(void *ctx);
    void *ctx;
} VolumeHooks;

/* `parent` is the screen root: the popup floats above every page. */
VolumePop *volume_pop_create(lv_obj_t *parent, const UiFonts *fonts,
                             const VolumeHooks *hooks);

/* Master value push (0..120); does not call the set hook. */
void volume_pop_set_value(VolumePop *pop, int value);

/* Re-read every source fader from the hooks (mix mode): the phone's AVRCP
 * level or a hardware key can move them behind the popup's back. */
void volume_pop_sync_sources(VolumePop *pop);

/* Hardware volume key while the popup is open: adjusts the focused fader.
 * Returns 1 when consumed, 0 when the caller should handle the key itself. */
int  volume_pop_key(VolumePop *pop, int dir);

void volume_pop_open(VolumePop *pop);
void volume_pop_toggle(VolumePop *pop);
void volume_pop_close(VolumePop *pop);
int  volume_pop_is_open(const VolumePop *pop);
lv_obj_t *volume_pop_obj(const VolumePop *pop);
void volume_pop_destroy(VolumePop *pop);

#endif /* PLAYER_PAGE_VOLUME_H */
