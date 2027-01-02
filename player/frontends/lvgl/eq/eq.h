/* eq.h - the Sound and Equalizer pages and backend worker hooks.
 *
 * Sound has the curve with bass, mid and treble and the sound effects;
 * Equalizer has the five bands and the preamp, one at a time, and the named
 * profile per headphone (ADR-0066).  Applying validates via eq_model.c and submits to the eq_backend
 * worker, which writes /proc/icx_audio_cxd3778gf_data/tct_sg + tone_apply on
 * device (gated by apply_gate) or a simulated proc dir on host (docs/eq.md).
 */
#ifndef PLAYER_EQ_H
#define PLAYER_EQ_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct EqUI EqUI;

typedef struct {
    /* The page hides itself, then calls on_close so the host can drop its
     * page-depth bookkeeping. */
    void (*on_close)(void *ctx);
    void (*on_toast)(void *ctx, const char *text);
    /* Called on the EQ worker thread: enter=1 pause/fade the stream,
     * enter=0 resume.  Optional; the device backend refuses to apply
     * without it (the host simulation can run without a gate). */
    int (*apply_gate)(void *ctx, int enter, char *err, size_t errn);
    /* Called after a successful apply with the requested loudness
     * compensation in dB.  Returns the value the volume layer could actually
     * apply (0 when no compensation is available).  Optional. */
    double (*on_compensation)(void *ctx, double want_db);
    /* Opens a settings page: "sound" or "dsp". */
    void (*on_settings)(void *ctx, const char *page);
    void *ctx;
} EqHooks;

EqUI *eq_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                   const EqHooks *hooks);
/* `full`: the Equalizer page with its five bands, else Sound. */
void  eq_ui_open(EqUI *ui, int full);
void  eq_ui_close(EqUI *ui);
int   eq_ui_is_open(const EqUI *ui);
/* The named profile in use, "" when none. */
const char *eq_ui_profile_name(const EqUI *ui);
/* MF_EXT_DSP arrived. */
void  eq_ui_effects_changed(EqUI *ui);
/* Deterministic --dump states: see eq_debug.c. */
void  eq_ui_debug(EqUI *ui, const char *state);
void  eq_ui_destroy(EqUI *ui);
/* Adopt the output clock family (44.1 kHz / 48 kHz) on an output-rate change:
 * a non-flat curve is re-sealed and pushed so the response stays calibrated.
 * note_family() only records it (used when the page is created, so opening the
 * page never writes the codec on its own). */
void  eq_ui_set_family(EqUI *ui, int family);
void  eq_ui_note_family(EqUI *ui, int family);

#endif /* PLAYER_EQ_H */
