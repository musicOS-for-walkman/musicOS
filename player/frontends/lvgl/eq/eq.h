/* eq.h - native 5-band PEQ page and backend worker hooks.
 *
 * LVGL port of ../eq-prototype: a 通用 view with three macro knobs and a 专业
 * view with draggable response nodes, a scrollable six-row slot list (five
 * bands + Preamp), numeric/text pads, and per-headphone named profiles
 * (ADR-0066).  Applying validates via eq_model.c and submits to the eq_backend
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
    void *ctx;
} EqHooks;

EqUI *eq_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                   const EqHooks *hooks);
void  eq_ui_open(EqUI *ui);
void  eq_ui_close(EqUI *ui);
int   eq_ui_is_open(const EqUI *ui);
/* Deterministic --dump states: eq, eq-pro, eq-pro-detail, eq-pro-preamp,
 * eq-pro-numpad, eq-pro-preamp-numpad, eq-profiles, eq-profiles-empty,
 * eq-profile-name, eq-profile-delete. */
void  eq_ui_debug(EqUI *ui, const char *state);
void  eq_ui_destroy(EqUI *ui);
/* Adopt the output clock family (44.1 kHz / 48 kHz) on an output-rate change:
 * a non-flat curve is re-sealed and pushed so the response stays calibrated.
 * note_family() only records it (used when the page is created, so opening the
 * page never writes the codec on its own). */
void  eq_ui_set_family(EqUI *ui, int family);
void  eq_ui_note_family(EqUI *ui, int family);

#endif /* PLAYER_EQ_H */
