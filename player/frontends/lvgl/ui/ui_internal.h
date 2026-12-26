/* ui_internal.h - the few ui.c facilities the app layer needs.
 *
 * The page adapters (settings / browser / USB DAC / power dialog) live in
 * app_ports.c because they are assembly, not screen code: they translate
 * SettingsHooks/BrowserHooks/UsbDacHooks into player actions.  ADR-0027 puts
 * that in the app layer, but it still needs a handful of things from ui.c:
 *
 *   - page depth bookkeeping (the status bar switches to the track title)
 *   - toast
 *   - queue selection / playback start
 *   - the two UI refreshers that used to be poked from the adapters
 *
 * Everything else stays private to ui.c.  If this list grows, the boundary is
 * wrong - do not add to it casually (docs/player-module-split.md section 3).
 */
#ifndef PLAYER_UI_INTERNAL_H
#define PLAYER_UI_INTERNAL_H

#include "frontends/lvgl/ui/ui.h"

/* A full-content page opened/closed: bumps page_depth and repaints the status
 * bar.  Every page adapter must call exactly one of these per open/close. */
void ui_page_enter(PlayerUI *ui);
void ui_page_leave(PlayerUI *ui);

void ui_show_toast(PlayerUI *ui, const char *text);

/* Start the track at library index `idx`; `autoplay` false only prepares it. */
void ui_select_index(PlayerUI *ui, int idx, int autoplay);
void ui_play_index(PlayerUI *ui, int idx);
void ui_play_row(PlayerUI *ui, int row);

/* Replace the play queue with `count` library indices and start at
 * indices[start].  The queue stays fixed (a temporary playlist) until replaced
 * or reset; `label` names it in the queue view and may be NULL.  Returns 1 on
 * success, 0 when any index is out of range or start is not in the list. */
int ui_queue_set(PlayerUI *ui, const int *indices, int count, int start,
                 const char *label, const UiQueueOrigin *origin);

/* Replace the queue with `count` library indices and start random playback:
 * the play mode becomes 随机播放, a random track starts first, and the rest of
 * the queue is shuffled.  Same return contract as ui_queue_set(). */
int ui_queue_set_shuffled(PlayerUI *ui, const int *indices, int count,
                          const char *label, const UiQueueOrigin *origin);

/* Rebuild the play queue from the whole library (drops a temporary playlist). */
void ui_playlist_order_reset(PlayerUI *ui);

/* Rebuild order[]/saved_order from a playback-session snapshot (ADR-0081):
 * `base` is the queue's base order as library indices (ignored when
 * `custom` == 0, where the whole library is the base), `seed`/`swap`/`anchor`
 * replay the shuffle pass, and `current` is the track that should end up at
 * order_pos.  Restores the queue label and origin too.  Returns 1 when the
 * queue was replaced, 0 when there was nothing usable. */
int ui_queue_restore(PlayerUI *ui, const int *base, int base_count, int custom,
                     const char *label, const UiQueueOrigin *origin,
                     uint32_t seed, int swap, int anchor, int current);

/* Repaint the transport, the progress row and the status bar. */
void ui_refresh_play(PlayerUI *ui);
void ui_refresh_progress(PlayerUI *ui);
void ui_refresh_status(PlayerUI *ui);
void ui_refresh_mode_ui(PlayerUI *ui);

#endif /* PLAYER_UI_INTERNAL_H */
