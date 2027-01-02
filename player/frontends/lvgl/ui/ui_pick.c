/* ui_pick.c - see ui_pick.h. */
#include "frontends/lvgl/ui/ui_pick.h"

#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "shared/i18n.h"
#include "shared/pathcfg.h"

#include <stdio.h>

void ui_pick_playlist(UiSheet *out, lv_obj_t *parent, const UiFonts *fonts,
                      const UiPickParams *p) {
    ui_sheet_open(out, parent, fonts, UI_PICK_H, TR(STR_BR_ADD_TO_PLAYLIST),
                  NULL, p->close_cb, p->user);
    if (p->count == 0)
        ui_note(out->body, 0, fonts, TR(STR_BR_NO_AVAILABLE_M3U), C_MUTED);
    int y = 0;
    for (int i = 0; i < p->count; i++) {
        UiRowParams rp = {
            .title = p->name_at(p->user, i),
            .sub = music_path_is_sd(p->path_at(p->user, i))
                       ? TR(STR_BR_M3U_SD) : TR(STR_BR_M3U_INTERNAL),
            .cb = p->row_cb, .user = p->user,
        };
        UiRow r = ui_row(out->body, y, fonts, &rp);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        y += r.h;
    }
}

int ui_m3u_append(const char *playlist, const char *track) {
    if (!playlist || !playlist[0] || !track || !track[0]) return -1;
    FILE *f = fopen(playlist, "a+e");
    if (!f) return -1;
    int need_nl = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 0 && fseek(f, sz - 1, SEEK_SET) == 0) {
            int c = fgetc(f);
            if (c != '\n' && c != '\r') need_nl = 1;
        }
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    if (need_nl) fputc('\n', f);
    int ok = fprintf(f, "%s\n", track) > 0;
    if (fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}
