/* shell_dump.h - deterministic frame dump for the split shell.
 *
 * ADR-0100 Phase 3 prerequisite: `dump-regress.py` used to drive
 * `musicos-player-host`, which rendered every page in one process.  The same
 * 67 software states and 7 GPU scenes now run through `musicos-shell-host` +
 * `musicosd-host`; this module owns the frame side, `app/debug_state.{h,c}`
 * owns the state table both frontends share.
 */
#ifndef PLAYER_SHELL_DUMP_H
#define PLAYER_SHELL_DUMP_H

#include "frontends/lvgl/app/debug_state.h"
#include "musicos_frontend/mf.h"

/* Apply `st` and write W*H*4 top-down BGRA to `path`.  With `gpu` the frame
 * comes from the real GLES2 scene readback; the call fails (non-zero) instead
 * of falling back to a software frame.  Returns 0 on success. */
int shell_dump_frame(PlayerUI *ui, MfClient *mf, const char *path,
                     const DebugState *st, int gpu);

#endif /* PLAYER_SHELL_DUMP_H */
