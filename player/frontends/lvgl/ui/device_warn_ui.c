/* ui/device_warn_ui.c - see device_warn_ui.h. */
#include "frontends/lvgl/ui/device_warn_ui.h"

#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_module.h"
#include "shared/i18n.h"
#include "shared/log.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

static void write_dismiss_stamp(void) {
    int fd = open(DEVICE_WARN_STAMP_PATH, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) close(fd);
}

static void dismiss_cb(lv_event_t *e) {
    PlayerUI *ui = (PlayerUI *)lv_event_get_user_data(e);
    if (!ui) return;
    int persist = ui->device_warn_persist;
    device_warn_ui_close(ui);
    if (persist) write_dismiss_stamp();
}

void device_warn_ui_close(PlayerUI *ui) {
    if (!ui) return;
    if (ui->device_warn) {
        lv_obj_delete(ui->device_warn);
        ui->device_warn = NULL;
    }
    ui->device_warn_persist = 0;
}

int device_warn_ui_is_open(const PlayerUI *ui) {
    return ui && ui->device_warn != NULL;
}

void device_warn_ui_show(PlayerUI *ui, const char *hw_label,
                         const char *image_label, int persist_stamp) {
    if (!ui || !ui->content) return;
    device_warn_ui_close(ui);
    /* Stop GPU home before adding the modal overlay (same invariant as
     * bt_prompt_show: one more GPU frame can cover the LVGL dialog). */
    if (gpu_home_active()) home_gpu_stop(ui);

    const char *hw = (hw_label && hw_label[0]) ? hw_label : TR(STR_UNKNOWN);
    const char *img = (image_label && image_label[0]) ? image_label : TR(STR_UNKNOWN);
    char body[320];
    snprintf(body, sizeof(body), TR(STR_DEVICE_MISMATCH_BODY_FMT), hw, img);

    const UiChoice choices[] = {
        { TR(STR_CONTINUE), UI_BTN_ACCENT, dismiss_cb, NULL },
    };
    ui->device_warn_persist = persist_stamp ? 1 : 0;
    ui->device_warn = ui_choice_open(ui->content, &ui->fonts,
                                     TR(STR_DEVICE_MISMATCH_TITLE), body,
                                     choices, 1, dismiss_cb, ui);
    if (ui->device_warn) lv_obj_move_foreground(ui->device_warn);
    LOG_I("device", "device mismatch modal shown: hw=%s image=%s\n", hw, img);
}
