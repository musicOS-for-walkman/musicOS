/* app/shell_restore.h - reconnect and panel-state helpers for
 * musicos-shell (ADR-0100 Phase 1c).
 *
 * Media resync is now owned by libmusicos_frontend (shadow snapshot + library
 * replica); this file only re-projects the committed view after a commit or an
 * explicit reconnect, and keeps the presenter/panel gate.
 */
#ifndef PLAYER_APP_SHELL_RESTORE_H
#define PLAYER_APP_SHELL_RESTORE_H

#include "musicos_frontend/mf.h"
#include "frontends/lvgl/ui/ui.h"

/* Adopt the daemon's authoritative panel state after a snapshot. */
void shell_sync_screen_from_snapshot(MfClient *client, PlayerUI *ui,
                                     int *screen_off);

/* Mem-resume presenter gate: set while the GPU must not poll (panel off or
 * waiting for the post-suspend EGL rebuild), and the rebuild itself. */
void shell_restore_set_mem_resume_wait(int on);
int shell_restore_mem_resume_wait(void);
int shell_restore_presenter_rebuild(void);

/* Explicit reconnect after the daemon restarted; the SDK then re-handshakes and
 * resyncs on its own.  Returns 1 on success. */
int shell_try_reconnect(MfClient *client, PlayerUI *ui, int *screen_off);

int shell_restore_take_resync(void);
void shell_restore_mark_resync(void);
/* Re-project the committed SDK view into the pages and the panel state. */
void shell_media_resync(MfClient *client, PlayerUI *ui, int *screen_off);
/* 1 while input should be frozen because the media view is being rebuilt. */
int shell_media_resyncing(void);

#endif /* PLAYER_APP_SHELL_RESTORE_H */
