/* ui_effects.h - the sound effects of the running DSP provider, for the pages
 * that only need "which ones are on".  Everything else, such as an effect's own
 * settings, is in settings/page_dsp.c. */
#ifndef PLAYER_UI_EFFECTS_H
#define PLAYER_UI_EFFECTS_H

#include <stddef.h>

#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_dsp.h"
#include "musicos_frontend/mf_view.h"

void ui_effects_bind(MfClient *mf);
/* Ask once when nothing is known yet; MF_EXT_DSP follows. */
void ui_effects_want(void);

/* The chosen provider of `v`, NULL when there is none. */
const MfDspProviderView *ui_effects_provider_of(const MfDspView *v);
/* The same for the live view; NULL also when effects are not available. */
const MfDspProviderView *ui_effects_provider(void);

/* An effect takes part: it and the main switch are on. */
int ui_effects_on(const MfDspEffectView *ef);
/* Off to on also turns the main switch on.  The others were shown as off then,
 * so they are turned off for real.  Returns -1 when the command failed. */
int ui_effects_set(int index, int on);

/* "A, B": the effects that take part, or "". */
void ui_effects_names(char *buf, size_t cap);
/* Why the effects that are on do nothing now; NULL when one works or none is on. */
const char *ui_effects_idle_text(void);
/* The rate the running effects put out, 0 when it is not reported. */
int ui_effects_out_rate(void);
/* The equalizer that is applied is not flat. */
int ui_eq_shapes(const MfEqView *eq);
/* Why an effect that is on does nothing now. */
const char *ui_effects_bypass_text(const char *reason);

#endif /* PLAYER_UI_EFFECTS_H */
