/* ui/ui_sync.c - when the sync screen opens and what it says (RFC-0009).
 *
 * copying -> looking for new songs -> finished, or -> stopped.  It opens by
 * itself at the start of a sync, stays closed for the rest of that sync when
 * the user closes it, and the API & MCP tile opens it again.  The end stays until
 * the user closes it or another sync copies something.
 */
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/page/lockscreen.h"
#include "frontends/lvgl/page/sync_screen.h"
#include "frontends/lvgl/ui/bt_addon_ui.h"
#include "frontends/lvgl/ui/device_warn_ui.h"
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_module.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/ui/web_confirm_ui.h"
#include "frontends/lvgl/visualizer/visualizer.h"
#include "shared/i18n.h"

#include <stdio.h>
#include <string.h>

typedef enum {
    SYNC_NONE = 0,
    SYNC_COPY,
    SYNC_SCAN,
    SYNC_DONE,
    SYNC_STOPPED,
} UiSyncStage;

/* The library scan starts a moment after the copy ends. */
#define SCAN_START_S 5

static void size_text(int64_t bytes, char *out, size_t cap) {
    if (bytes >= 1000000000)
        snprintf(out, cap, "%.1f GB", (double)bytes / 1e9);
    else
        snprintf(out, cap, "%d MB", (int)((bytes + 500000) / 1000000));
}

static int permille(int64_t part, int64_t all) {
    if (all <= 0) return -1;
    if (part >= all) return 1000;
    return part > 0 ? (int)((double)part * 1000.0 / (double)all) : 0;
}

/* Known only with the app's own totals. */
static int copy_permille(const MfWebView *w) {
    const MfSyncProgress *p = &w->sync_progress;
    if (p->bytes_total > 0) return permille(p->bytes, p->bytes_total);
    if (p->files_total > 0) return permille(p->files, p->files_total);
    return -1;
}

static void render(PlayerUI *ui, const MfWebView *w,
                   const MfLibrarySummaryView *lib) {
    int stage = ui->sync.stage;
    const MfSyncProgress *p = stage == SYNC_COPY ? &w->sync_progress : &ui->sync.end;
    /* An app may also send small files of its own that its total leaves out. */
    int copied = p->files_total > 0 && p->files > p->files_total ? p->files_total
                                                                 : p->files;
    char from[160] = "", files[64], size[24], total[24], sizes[64];
    if (p->name[0]) snprintf(from, sizeof(from), TR(STR_SYNCSCR_FROM_FMT), p->name);
    size_text(p->bytes, size, sizeof(size));
    snprintf(sizes, sizeof(sizes), "%s", size);
    snprintf(files, sizeof(files), TR(STR_SYNCSCR_FILES_FMT), copied);
    if (p->files_total > 0 && stage != SYNC_DONE)
        snprintf(files, sizeof(files), TR(STR_SYNCSCR_FILES_OF_FMT), copied,
                 p->files_total);
    if (p->bytes_total > 0 && stage != SYNC_DONE) {
        size_text(p->bytes_total, total, sizeof(total));
        snprintf(sizes, sizeof(sizes), TR(STR_SYNCSCR_SIZE_OF_FMT), size, total);
    }
    SyncScreenText t = {
        .from = from, .percent = -1, .count = -1, .caption = "", .file = "",
        .folder = "", .note = "", .files = files, .size = sizes,
        .button = TR(STR_SYNCSCR_HIDE),
    };
    /* Nobody sees it on a dark or locked screen. */
    int seen = !display_is_paused() && !lockscreen_is_open(ui->lockscreen);

    if (stage == SYNC_COPY) {
        int part = ui->sync.part;
        t.title = TR(p->quiet ? STR_SYNCSCR_QUIET : STR_SYNCSCR_SYNCING);
        t.moving = seen && !p->quiet;
        if (part >= 0) {
            t.percent = part / 10;
        } else {
            /* The count is already inside the ring. */
            t.count = copied;
            t.caption = TR(STR_SYNCSCR_FILES_CAPTION);
            t.files = "";
        }
        t.file = p->file;
        t.folder = p->folder;
        t.note = TR(STR_SYNCSCR_PREPARING);
    } else if (stage == SYNC_SCAN) {
        t.title = TR(STR_SYNCSCR_SCAN);
        t.moving = seen;
        if (lib->scanning && lib->scan_total > 0)
            t.percent = permille(lib->scan_done, lib->scan_total) / 10;
        t.note = TR(STR_SYNCSCR_SCAN_NOTE);
    } else {
        int done = stage == SYNC_DONE;
        int part = ui->sync.end_part;
        t.title = TR(done ? STR_SYNCSCR_DONE : STR_SYNCSCR_STOPPED);
        t.ring = done ? UI_RING_DONE : UI_RING_STOPPED;
        t.percent = done ? 100 : part >= 0 ? part / 10 : -1;
        if (!done && part < 0) t.count = copied;
        t.caption = TR(STR_SYNCSCR_FILES_CAPTION);
        t.note = TR(done ? STR_SYNCSCR_DONE_NOTE : STR_SYNCSCR_STOPPED_NOTE);
        t.button = TR(STR_SYNCSCR_CLOSE);
    }
    sync_screen_set(ui->sync.screen, &t);
}

static void close_screen(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    ui->sync.hidden = 1;
    ui->sync.ended = SYNC_NONE;
    if (ui->sync.stage == SYNC_DONE || ui->sync.stage == SYNC_STOPPED)
        ui->sync.stage = SYNC_NONE;
    sync_screen_hide(ui->sync.screen);
    ui_refresh_status(ui);
}

/* Something that waits for the user's answer, or fills the whole panel. */
static int other_in_front(const PlayerUI *ui) {
    return ui->bt_prompt || device_warn_ui_is_open(ui) ||
           player_ui_power_dialog_open(ui) ||
           web_confirm_ui_is_open(ui->web_confirm) ||
           bt_addon_ui_is_open(ui->bt_addon) ||
           (ui->visualizer && visualizer_ui_is_open(ui->visualizer));
}

static void open_screen(PlayerUI *ui) {
    if (!ui->sync.screen)
        ui->sync.screen = sync_screen_create(ui->content, &ui->fonts,
                                             close_screen, ui);
    if (!ui->sync.screen || sync_screen_is_open(ui->sync.screen)) return;
    ui_release_scenes(ui);
    sync_screen_show(ui->sync.screen);
    lockscreen_raise(ui->lockscreen);
    if (!display_is_paused()) display_force_redraw();
}

static void set_stage(PlayerUI *ui, UiSyncStage stage) {
    if ((int)stage == ui->sync.stage) return;
    if (stage == SYNC_COPY) ui->sync.hidden = 0;
    if (stage == SYNC_SCAN) ui->sync.scan_wait_s = ui->sync.scan_seen = 0;
    ui->sync.stage = stage;
    if (stage >= SYNC_SCAN && !ui->sync.hidden) ui->sync.ended = stage;
    /* The user closed the screen, but wants to know how it ended. */
    if (ui->sync.hidden && (stage == SYNC_DONE || stage == SYNC_STOPPED))
        ui_show_toast(ui, TR(stage == SYNC_DONE ? STR_SYNCSCR_DONE
                                                : STR_SYNCSCR_STOPPED));
}

static void follow(PlayerUI *ui, const MfWebView *w,
                   const MfLibrarySummaryView *lib) {
    const char *state = w->sync_progress.state;
    if (!strcmp(state, "syncing")) {
        ui->sync.part = copy_permille(w);
        set_stage(ui, SYNC_COPY);
    } else if (ui->sync.stage == SYNC_COPY) {
        /* An end is news only to who saw the sync: not after a restart. */
        if (state[0]) {
            ui->sync.end = w->sync_progress;
            ui->sync.end_part = ui->sync.part;
            set_stage(ui, !strcmp(state, "done") ? SYNC_SCAN : SYNC_STOPPED);
        } else {
            /* Nothing was copied: back to the end that was still shown. */
            set_stage(ui, (UiSyncStage)ui->sync.ended);
        }
    }
    if (ui->sync.stage == SYNC_SCAN) {
        if (lib->scanning) ui->sync.scan_seen = 1;
        else if (ui->sync.scan_seen || ui->sync.scan_wait_s >= SCAN_START_S)
            set_stage(ui, SYNC_DONE);
    }

    if (ui->sync.stage == SYNC_NONE) {
        sync_screen_hide(ui->sync.screen);
        return;
    }
    if (!ui->sync.hidden && !sync_screen_is_open(ui->sync.screen) &&
        !other_in_front(ui))
        open_screen(ui);
    if (sync_screen_is_open(ui->sync.screen)) render(ui, w, lib);
}

void player_ui_sync_progress(PlayerUI *ui) {
    const MfView *v = ui ? ui_view(ui) : NULL;
    if (v) follow(ui, &v->web, &v->library);
}

void ui_sync_tick(PlayerUI *ui) {
    if (!ui || ui->sync.stage == SYNC_NONE) return;
    if (ui->sync.stage == SYNC_SCAN) ui->sync.scan_wait_s++;
    player_ui_sync_progress(ui);
}

int ui_sync_reopen(PlayerUI *ui) {
    if (ui->sync.stage != SYNC_COPY && ui->sync.stage != SYNC_SCAN) return 0;
    ui->sync.hidden = 0;
    player_ui_sync_progress(ui);
    return 1;
}

/* --dump: copy, plain (no totals), extra (more than announced), quiet, scan, done, stopped. */
void player_ui_debug_sync(PlayerUI *ui, const char *state) {
    static MfWebView w;
    MfLibrarySummaryView lib = { .scanning = !strcmp(state, "scan"),
                                 .scan_done = 5210, .scan_total = 8342 };
    MfSyncProgress *p = &w.sync_progress;
    memset(&w, 0, sizeof(w));
    snprintf(p->name, sizeof(p->name), "Media Ferry (Studio)");
    snprintf(p->file, sizeof(p->file), "04 Long Way Round (Live at the Harbour, 2024 Remaster).flac");
    snprintf(p->folder, sizeof(p->folder), "The Example Band/Night Ferry");
    p->files = 37;
    p->bytes = 1240000000;
    p->file_bytes = 21000000;
    p->file_size = 34000000;
    if (strcmp(state, "plain") != 0) {
        p->files_total = 112;
        p->bytes_total = 3900000000;
    }
    if (!strcmp(state, "extra")) p->files = 113;
    p->quiet = !strcmp(state, "quiet");
    ui->sync.stage = !strcmp(state, "scan") ? SYNC_SCAN
                     : !strcmp(state, "done") ? SYNC_DONE
                     : !strcmp(state, "stopped") ? SYNC_STOPPED : SYNC_COPY;
    ui->sync.part = ui->sync.end_part = copy_permille(&w);
    ui->sync.end = *p;
    open_screen(ui);
    render(ui, &w, &lib);
    ui->sync.stage = SYNC_NONE;
}
