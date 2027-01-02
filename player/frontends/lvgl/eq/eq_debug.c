/* eq_debug.c - fixed states of the EQ pages for the test pictures:
 *   eq, eq-applied, eq-pro, eq-pro-detail, eq-pro-preamp, eq-pro-shape,
 *   eq-pro-numpad, eq-pro-preamp-numpad, eq-profiles, eq-profiles-empty,
 *   eq-profile-name, eq-profile-delete
 */
#include "frontends/lvgl/eq/eq_internal.h"

#include <string.h>

void eq_ui_debug(EqUI *ui, const char *state) {
    if (!ui) return;
    const char *s = state ? state : "eq";
    const int profiles = !strncmp(s, "eq-profile", 10);
    const int pro = !strncmp(s, "eq-pro", 6);      /* the profiles as well */
    eq_edit_close(ui);
    eq_profiles_close(ui);
    eq_state_demo(&ui->st);
    ui->demo = 1;
    ui->st.dirty = strcmp(s, "eq-applied") != 0;
    ui->from_sound = 1;
    ui->view = pro ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;
    ui->st.view = ui->view;
    ui->selected = strstr(s, "preamp") ? EQ_TAB_PRE : !strcmp(s, "eq-pro") ? 0 : 2;
    ui->st.band[3].on = strcmp(s, "eq-pro-detail") != 0;
    if (profiles) {
        eq_profiles_demo(ui, !strcmp(s, "eq-profiles-empty"));
        ui->st.dirty = !strcmp(s, "eq-profile-name");
    }
    eq_ui_set_view(ui, ui->view);
    if (!strcmp(s, "eq-pro-numpad")) eq_edit_open_num(ui, EQ_NUM_GAIN, 2);
    if (!strcmp(s, "eq-pro-preamp-numpad")) eq_edit_open_num(ui, EQ_NUM_PREAMP, -1);
    if (!strcmp(s, "eq-pro-shape")) eq_pro_open_choice(ui);
    if (!profiles) return;
    if (!strcmp(s, "eq-profile-name")) eq_profiles_open_save_as(ui);
    else if (!strcmp(s, "eq-profile-delete")) eq_profiles_open_delete_demo(ui);
    else eq_profiles_open(ui);
}
