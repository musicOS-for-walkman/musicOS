/* ui/device_warn_ui.h - non-blocking boot warning modal for NVP mismatch.
 *
 * Ownership & invariants:
 *   - Uses the shared ui_choice_open() single-button modal card (docs/ui-design.md).
 *   - Owned by PlayerUI (`ui->device_warn`): allocated on demand, deleted on
 *     dismissal so zero widgets remain in the tree at rest.
 *   - Stops the GPU home scene before opening so the Mali-450 surface cannot
 *     cover the LVGL modal.
 *   - When `persist_stamp` is non-zero, dismissing creates DEVICE_WARN_STAMP_PATH
 *     in tmpfs so switching frontends or restarting musicos-shell within the
 *     same boot does not show the warning again.
 */
#ifndef PLAYER_UI_DEVICE_WARN_UI_H
#define PLAYER_UI_DEVICE_WARN_UI_H

#include "frontends/lvgl/ui/ui.h"

#define DEVICE_WARN_STAMP_PATH "/tmp/musicos-device-warn-dismissed"

void device_warn_ui_show(PlayerUI *ui, const char *hw_label,
                         const char *image_label, int persist_stamp);
void device_warn_ui_close(PlayerUI *ui);
int  device_warn_ui_is_open(const PlayerUI *ui);

#endif /* PLAYER_UI_DEVICE_WARN_UI_H */
