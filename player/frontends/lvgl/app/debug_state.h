/* debug_state.h - the `--state` table shared by the in-process player and the
 * split shell (ADR-0100 Phase 3 prerequisite).
 *
 * A state name expands into a small struct, and the same struct is applied to
 * a PlayerUI in both frontends.  The name -> field mapping and the page-open
 * order therefore have one owner instead of two drifting copies; `dump-regress`
 * renders the exact same 67 states through either binary.
 *
 * `debug_state_apply()` only touches UI pages and overlays.  Preparing a UI
 * (display_create/player_ui_init, selecting the first track) stays with the
 * caller: the in-process player builds a throwaway UI, the shell already owns
 * one bound to the daemon.
 */
#ifndef PLAYER_DEBUG_STATE_H
#define PLAYER_DEBUG_STATE_H

#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/gpu_scene.h"

typedef struct {
    double pull;
    int playlist;
    int scanning;
    int settings;
    const char *settings_page;
    const char *about;          /* browser_ui_debug_about() */
    const char *browser_kind;
    const char *browser_page;
    const char *usbdac_state;
    const char *btsink_state;
    const char *visualizer_state;
    const char *eq_state;
    int power_dialog;
    int device_mismatch;
    int path;
    int volume_pop;
    int trackinfo;
    int lockscreen;
    const char *sync_state;
    const char *elements;        /* host builds only, see debug_elements.h */
    /* --audio-file; the in-process dump can substitute one track. */
    const char *audio_file;
} DebugState;

/* Zero every field (pull stays 0: the compact home breakpoint). */
void debug_state_reset(DebugState *st);

/* Expand one --state NAME.  Later calls layer on top of earlier ones, exactly
 * like repeated flags always did; an unknown name only resets the pull. */
void debug_state_parse(const char *name, DebugState *st);

/* Apply the page/overlay parts to an initialised PlayerUI.  `gpu` is non-zero
 * for --dump-gpu: the visualizer keeps its GPU scene, the software dump pins it
 * to the LVGL canvas so the frame stays byte-identical. */
void debug_state_apply(PlayerUI *ui, const DebugState *st, int gpu);

/* Which GPU scene the state is supposed to end up on. */
GpuScene debug_state_want_scene(const DebugState *st);

#endif /* PLAYER_DEBUG_STATE_H */
