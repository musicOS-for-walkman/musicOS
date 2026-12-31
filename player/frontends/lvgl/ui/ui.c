/* ui.c - musicOS main screen for the musicOS player (480x800 / 480x854) */
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_library.h"
#include "musicos_frontend/mf_commands.h"
#include "musicos_platform/present.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/eq/eq.h"
#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/visualizer/visualizer.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "shared/pathcfg.h"
#include "shared/platform.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/page/volume.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/page/cover.h"
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/page/mini.h"
#include "frontends/lvgl/page/pull.h"
#include "frontends/lvgl/page/toast.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/gpu_panel.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/page/trackinfo.h"
#include "frontends/lvgl/page/lockscreen.h"
#include "power_ui.h"
#include "frontends/lvgl/ui/web_confirm_ui.h"
#include "frontends/lvgl/ui/bt_addon_ui.h"
#include "frontends/lvgl/ui/dsp_addon_ui.h"
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_module.h"
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static PlayerUI *g_ui;
void ui_playlist_order_reset(PlayerUI *ui);

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* metadata / playback                                                 */
/* ------------------------------------------------------------------ */

void ui_refresh_status(PlayerUI *ui) {
    if (!ui || !ui->statusbar) return;
    const MfView *v = ui_view(ui);
    if (!v) return;
    const MfTrackInfo *t =
        v->playback.song >= 0 ? ui_lib_borrow(v->playback.song) : NULL;
    const char *track_title = v->playback.title[0] ? v->playback.title
                                                   : (t ? t->title : "");
    /* Mini, secondary pages, and lock screen (when a track is loaded) show the
     * current track title; the main player shows the transport state. */
    int secondary = pull_value(ui->pull) <= -0.5 || ui->page_depth > 0 ||
                    (lockscreen_is_open(ui->lockscreen) && track_title[0]);
    const char *title = secondary ? track_title : NULL;
    if (statusbar_set_transport(ui->statusbar, v->playback.playing != 0,
                                secondary, title))
        gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
}

/* Track non-player pages so the global status bar can switch to the title.
 * Every full-content page (playlist today; library/settings later) enters on
 * open and leaves on close. */
void ui_page_enter(PlayerUI *ui) {
    if (!ui) return;
    ui->page_depth++;
    LOG_I("ui", "page enter depth=%d\n", ui->page_depth);
    ui_refresh_status(ui);
}

void ui_page_leave(PlayerUI *ui) {
    if (!ui) return;
    if (ui->page_depth > 0) ui->page_depth--;
    LOG_I("ui", "page leave depth=%d\n", ui->page_depth);
    ui_refresh_status(ui);
}

void ui_refresh_play(PlayerUI *ui) {
    const MfView *v = ui_view(ui);
    if (!v) return;
    int playing = v->playback.playing ? 1 : 0;
    mini_player_set_playing(ui->mini, playing);
    nowplaying_set_playing(ui->nowplaying, playing);
    ui_refresh_status(ui);
    /* Mini bar and main transport both carry the play/pause glyph.  Only on an
     * actual change: a no-op refresh must not dirty the folded mini layer. */
    if (ui->home_seen_playing != playing) {
        ui->home_seen_playing = playing;
        gpu_home_mark_dirty(GPU_HOME_DIRTY_TRANSPORT);
    }
}

void ui_refresh_progress(PlayerUI *ui) {
    const MfView *v = ui_view(ui);
    if (!v) return;
    int duration = (int)(v->playback.duration_ms / 1000);
    int elapsed = (int)(v->playback.position_ms / 1000);
    /* A scrub in progress is local until the user commits it. */
    if (ui->seek_preview_s >= 0) elapsed = ui->seek_preview_s;
    if (duration <= 0) return;
    int pct = (int)((int64_t)elapsed * 1000 / duration);
    if (pct < 0) pct = 0;
    if (pct > 1000) pct = 1000;
    mini_player_set_progress(ui->mini, pct);
    nowplaying_set_progress(ui->nowplaying, elapsed, duration);
    /* Throttled to 1 Hz by the caller, so this costs one small re-raster per
     * second; without it the mini bar and the amber fill lag a whole track
     * behind the progress thumb (2026-11-26 GPU-home report).  Skip repeats:
     * a paused page would otherwise re-raster the folded mini bar every tick. */
    if (ui->home_seen_pct != pct || ui->home_seen_elapsed != elapsed) {
        ui->home_seen_pct = pct;
        ui->home_seen_elapsed = elapsed;
        gpu_home_mark_dirty(GPU_HOME_DIRTY_PROGRESS);
    }
}

void ui_refresh_mode_ui(PlayerUI *ui) {
    update_mode_ui(ui);
}

void update_mode_ui(PlayerUI *ui) {
    const MfView *v = ui_view(ui);
    if (!v) return;
    int mode = (int)v->playback.mode;
    nowplaying_set_mode(ui->nowplaying, mode);
    if (ui->home_seen_mode != mode) {
        ui->home_seen_mode = mode;
        gpu_home_mark_dirty(GPU_HOME_DIRTY_TRANSPORT);
    }
}

/* Playlist hooks for page_playlist.c.  The queue (order[], order_pos,
 * order_custom) stays here: next/prev/shuffle operate on it. */
void ui_play_index(PlayerUI *ui, int idx);

static void playlist_sync_cb(void *ctx) {
    library_sync_order((PlayerUI *)ctx);
}

static int playlist_count_cb(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    return v ? v->queue.count : 0;
}

static int playlist_pos_cb(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    return v ? v->queue.pos : 0;
}

static int playlist_track_at_cb(void *ctx, int row) {
    PlayerUI *ui = (PlayerUI *)ctx;
    const MfView *v = ui_view(ui);
    if (!v || row < 0 || row >= v->queue.count) return -1;
    /* The public SDK keeps queue rows opaque; resolve the row's path back to
     * the library replica until the page switches to MfTrackRef (3c). */
    MfQueueRow qr;
    if (!ui->mf || !mf_queue_row_at(ui->mf, row, &qr) || !qr.path[0]) return -1;
    return ui_lib_find_path(qr.path);
}

static int playlist_custom_cb(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    return v ? v->queue.custom : 0;
}

/* Named temporary playlists (album/artist/folder/m3u) show their own label;
 * an unnamed custom queue stays "队列" and the whole library "音乐库". */
static const char *playlist_label_cb(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    if (!v || !v->queue.custom || !v->queue.label[0]) return NULL;
    return v->queue.label;
}

static void playlist_play_cb(void *ctx, int row, int idx) {
    (void)idx;
    ui_play_row((PlayerUI *)ctx, row);
}

static void playlist_track_info_cb(void *ctx, int idx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !ui->trackinfo) return;
    const MfTrackInfo *t = idx >= 0 ? ui_lib_borrow(idx) : NULL;
    if (t) track_info_open(ui->trackinfo, t);
}

static unsigned playlist_statusbar_version_cb(void *ctx) {
    (void)ctx;
    return player_ui_statusbar_version();
}

static void playlist_on_open_cb(void *ctx) {
    ui_page_enter((PlayerUI *)ctx);
}

static int playlist_has_origin_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    return player_ui_queue_origin(ui, NULL);
}

static void playlist_jump_origin_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!player_ui_queue_origin(ui, NULL)) return;
    /* Set before closing: the close transition's done callback reopens the
     * browser at the saved page/scroll. */
    ui->jump_to_origin = 1;
    playlist_view_close(ui->playlist);
}

static void playlist_on_close_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    ui_page_leave(ui);
    if (ui->jump_to_origin) {
        ui->jump_to_origin = 0;
        player_ui_open_queue_origin(ui);
    }
}

void ui_show_toast(PlayerUI *ui, const char *text) {
    if (!ui || !ui->toast) return;
    char loc[256];
    const char *msg = i18n_localize(text, loc, sizeof(loc));
    toast_show(ui->toast, msg);
    /* The visualizer's full-screen layer is created after the toast, so a
     * message shown while it is open must be raised explicitly. */
    toast_raise(ui->toast);
}

void player_ui_show_message(PlayerUI *ui, const char *text) {
    if (!text || !text[0]) return;
    ui_show_toast(ui, text);
}

/* Mini-player hooks: same three actions as the transport, one layer down. */
static void mini_toggle_cb(void *ctx) {
    player_ui_toggle_play((PlayerUI *)ctx);
}

static void mini_prev_cb(void *ctx) {
    player_ui_next((PlayerUI *)ctx, -1);
}

static void mini_next_cb(void *ctx) {
    player_ui_next((PlayerUI *)ctx, 1);
}

/* ------------------------------------------------------------------ */
/* Bluetooth entries: enable prompt + source/sink routing              */
/* ------------------------------------------------------------------ */

#if !defined(MUSICOS_HOST) || defined(MUSICOS_SIM)

#endif /* !MUSICOS_HOST */

/* Quick-menu tile dispatcher: the menu knows only indices, the routes and the
 * "ignore the click that ended a drag" rule live here. */
static void pull_relayout_cb(void *ctx) {
    ui_refresh_status((PlayerUI *)ctx);
}

/* LVGL bubbles events to ancestors only when the chain opts in; the pull
 * gesture listens on the content layer. */
static void enable_event_bubble(lv_obj_t *o) {
    lv_obj_set_event_bubble(o, true);
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) enable_event_bubble(lv_obj_get_child(o, (int32_t)i));
}

static void quick_tile_cb(void *ctx, int idx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    /* A click that ended a drag opens nothing: do not tear the scene down for
     * it.  This ran before the check and turned every mini/normal pull whose
     * finger started on a tile into a needless stop/restart, which also
     * re-blitted the pre-gesture snapshots (2026-11-30 mini-flicker report). */
    if (pull_take_suppress_click(ui->pull)) return;
    if (idx == QUICK_TILE_MORE || idx == QUICK_TILE_MAIN) {
        quick_menu_show_more(ui->quick, idx == QUICK_TILE_MORE);
        return;
    }
    if (gpu_home_active()) home_gpu_stop(ui);
    if (idx == QUICK_TILE_BACK) {
        player_ui_open_queue_origin(ui);
        return;
    }
    if (idx == 5) {
        player_ui_open_settings(ui, "root");
        return;
    }
    if (idx == 0) {
        player_ui_open_browser(ui, "m3u", "root");
        return;
    }
    if (idx == 1) {
        player_ui_open_browser(ui, "library", "root");
        return;
    }
    if (idx == 2) {
        player_ui_open_browser(ui, "files", "root");
        return;
    }
    if (idx == 6) {
        player_ui_open_usbdac(ui);
        return;
    }
    if (idx == 4) {
        player_ui_open_visualizer(ui);
        return;
    }
    if (idx == 3 || idx == 7) {
        /* No host #ifdef: whether a Bluetooth backend exists is the backend's
         * answer (the sim one will say yes once it lands). */
        bt_open_flow(ui, idx == 7 ? BT_TARGET_SINK : BT_TARGET_SOURCE);
        return;
    }
    if (idx == 8) {
        /* The shutdown/reboot dialog already exists for the power-key long
         * press; the tile is the same action, not a prototype. */
        player_ui_power_dialog(ui, 1);
        return;
    }
    if (idx == 9) {
        player_ui_open_eq(ui);
        return;
    }
    if (idx == 10) {
        player_ui_open_settings(ui, "airplay");
        return;
    }
    if (idx == 11) {
        sync_open_flow(ui);
        return;
    }
    char buf[64];
    snprintf(buf, sizeof(buf), TR(STR_UI_NOT_IMPLEMENTED_FMT),
             quick_menu_tile_name(idx));
    ui_show_toast(ui, buf);
}

/* Visualizer hooks: the page is a pure view of the current player state. */
static void visualizer_get_playback_cb(void *ctx, VisPlayback *out) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!out) return;
    memset(out, 0, sizeof(*out));
    const MfView *v = ui ? ui_view(ui) : NULL;
    if (!v) return;
    const MfTrackInfo *t =
        v->playback.song >= 0 ? ui_lib_borrow(v->playback.song) : NULL;
    if (t) {
        snprintf(out->title, sizeof(out->title), "%s", t->title);
        i18n_localize(t->artist, out->artist, sizeof(out->artist));
        out->sample_rate = t->sample_rate;
    }
    out->elapsed = (int)(v->playback.position_ms / 1000);
    out->duration = (int)(v->playback.duration_ms / 1000);
    if (out->duration <= 0 && t) out->duration = (int)(t->duration_ms / 1000);
    out->playing = v->playback.playing ? 1 : 0;
}

static int visualizer_display_paused_cb(void *ctx) {
    (void)ctx;
    return display_is_paused();
}

static void visualizer_get_options_cb(void *ctx, VisOptions *out) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->keep_screen_on = 1;
    if (ui && ui->power_get_config) {
        PowerConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        ui->power_get_config(ui->power_config_ctx, &cfg);
        out->high_fps = cfg.vis_high_fps ? 1 : 0;
        out->keep_screen_on = cfg.vis_keep_awake ? 1 : 0;
    }
}

static void visualizer_enter_cb(void *ctx, int mode) {
    (void)ctx;
    (void)mode;
}

static void visualizer_exit_cb(void *ctx, int mode) {
    (void)ctx;
    (void)mode;
}

/* Now-playing view hooks: the view renders, these keep the player state. */
static void nowplaying_toggle_cb(void *ctx) {
    player_ui_toggle_play((PlayerUI *)ctx);
}

static void nowplaying_prev_cb(void *ctx) {
    player_ui_next((PlayerUI *)ctx, -1);
}

static void nowplaying_next_cb(void *ctx) {
    player_ui_next((PlayerUI *)ctx, 1);
}

static void nowplaying_list_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!playlist_view_is_open(ui->playlist)) playlist_view_open(ui->playlist);
    else playlist_view_close(ui->playlist);
}

static void nowplaying_mode_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    /* The order/repeat state machine lives in the daemon core; this shell only
     * renders the result through the mode event. */
    const MfView *v = ui_view(ui);
    if (!v) return;
    if (ui->mf) {
        static const char *const order[] = { "seq", "shuffle", "one", "pause" };
        int next = ((int)v->playback.mode + 1) % 4;
        MfOpId op = 0;
        (void)mf_cmd_set_mode(ui->mf, order[next], &op);
        return;
    }
}

static void nowplaying_seek_preview_cb(void *ctx, int x, int w) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || w <= 0) return;
    const MfView *v = ui_view(ui);
    if (!v) return;
    int duration = (int)(v->playback.duration_ms / 1000);
    if (duration <= 0) return;
    /* Local preview: the committed view (and the daemon) must not move while
     * the user is still dragging the thumb. */
    ui->seek_preview_s = (int)((int64_t)x * duration / w);
    ui_refresh_progress(ui);
}

static void nowplaying_seek_commit_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    if (ui->seek_preview_s >= 0 && ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_seek_ms(ui->mf, (int64_t)ui->seek_preview_s * 1000, &op);
        ui->seek_preview_s = -1;
        return;
    }
}

/* Song-info sheet: the index rows close the sheet, then ask the app layer to
 * rebuild 资料库 → 艺术家/专辑 and open the detail page.  `browser_ui_open_origin`
 * (ADR-0041) already knows how to build that parent stack from a page key. */
static void trackinfo_open_artist_cb(void *ctx, const char *artist) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !artist || !artist[0]) return;
    if (!player_ui_open_library_page(ui, UI_QUEUE_ORIGIN_LIB_ARTIST, artist, NULL))
        ui_show_toast(ui, TR(STR_UI_OPEN_ARTIST_ERR));
}

static void trackinfo_open_album_cb(void *ctx, const char *album,
                                    const char *album_artist) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !album || !album[0]) return;
    if (!player_ui_open_library_page(ui, UI_QUEUE_ORIGIN_LIB_ALBUM, album,
                                     album_artist))
        ui_show_toast(ui, TR(STR_UI_OPEN_ALBUM_ERR));
}

static void trackinfo_open_file_cb(void *ctx, const char *path) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui && path && path[0]) player_ui_open_file_dir(ui, path);
}

static void trackinfo_toast_cb(void *ctx, const char *text) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui && text && text[0]) ui_show_toast(ui, text);
}

static int home_pull_bp(double pull) {
    if (pull <= -0.5) return -1;
    if (pull >= 0.5) return 1;
    return 0;
}

static void cover_pressed_cb(lv_event_t *e) {
    PlayerUI *ui = (PlayerUI *)lv_event_get_user_data(e);
    if (!ui) return;
    ui->cover_press_pull = pull_value(ui->pull);
    ui->cover_press_bp = home_pull_bp(ui->cover_press_pull);
}

static void cover_long_press_cb(lv_event_t *e) {
    PlayerUI *ui = (PlayerUI *)lv_event_get_user_data(e);
    if (!ui || !ui->trackinfo) return;
    double pull = pull_value(ui->pull);
    /* Only a long press that stayed at the same breakpoint (and essentially
     * the same pull value) is a song-info gesture.  A press that crossed
     * compact/expanded/mini while the finger was down is a layout drag, not
     * a request to open details. */
    if (home_pull_bp(pull) != ui->cover_press_bp) return;
    if (fabs(pull - ui->cover_press_pull) > 0.01) return;
    /* pull_is_moving() is true for the whole press (polling), so it cannot be
     * used here; the pull delta and breakpoint checks already reject drags. */
    const MfView *v = ui_view(ui);
    const MfTrackInfo *t =
        v && v->playback.song >= 0 ? ui_lib_borrow(v->playback.song) : NULL;
    if (t) track_info_open(ui->trackinfo, t);
}

/* ------------------------------------------------------------------ */
/* cover / metadata / transport                                        */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* quick menu                                                          */
/* ------------------------------------------------------------------ */

/* mini player                                                         */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* pull / gesture                                                      */
/* ------------------------------------------------------------------ */

/* playback timer / public API                                         */
/* ------------------------------------------------------------------ */

/* Cheap order fingerprint: only used to decide whether a queue snapshot has
 * to be rewritten, so a collision just costs one extra write. */

/* The Bluetooth / USB DAC / receiver tiles show live state instead of the
 * static labels they were created with.  Runs on the 1 s UI tick: the
 * snapshot copies are cheap and the setter skips unchanged text, so the GPU
 * home scene only re-snapshots a tile when its status really moved. */
/* Snapshot for the home tiles.  The split shell reads the committed view; the
 * in-process/wasm builds keep the backend snapshots until Phase 4. */
/* Snapshot for the home tiles: all three peripheral states come straight from
 * the committed MfView (ADR-0100 A13: no backend structs or includes). */
static void quick_tiles_refresh(PlayerUI *ui) {
    if (!ui || !ui->quick) return;
    const MfView *v = ui_view(ui);
    if (!v) return;
    char sub[64];
    const MfBtView *b = &v->bt;
    /* Tile 3: A2DP source.  Pairing/scanning win over the peer name so the
     * tile reports what the user just triggered. */
    if (!b->powered || !strcmp(b->state, "off") || !b->state[0]) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_OFF));
    } else if (!strcmp(b->state, "init")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_INIT));
    } else if (b->discovering || !strcmp(b->state, "scanning")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_SCANNING));
    } else if (!strcmp(b->state, "pairing") || !strcmp(b->state, "connecting")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_CONNECTING));
    } else if (b->current[0]) {
        const char *name = NULL;
        for (int i = 0; i < b->device_count; i++)
            if (!strcmp(b->devices[i].address, b->current) && b->devices[i].name[0]) {
                name = b->devices[i].name;
                break;
            }
        if (name) snprintf(sub, sizeof(sub), "%s", name);
        else if (b->codec[0]) snprintf(sub, sizeof(sub), TR(STR_HOME_STATUS_CONN_FMT), b->codec);
        else snprintf(sub, sizeof(sub), "%s", TR(STR_CONNECTED));
    } else if (!strcmp(b->state, "error")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_CONN_ERR));
    } else {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_ON_DISCONN));
    }
    quick_menu_set_tile_sub(ui->quick, 3, sub);

    /* Tile 6: USB DAC mode owner. */
    const MfUsbDacView *u = &v->usbdac;
    if (!u->present || !u->available) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_NA));
    } else if (!strcmp(u->state, "connecting")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_SWITCHING));
    } else if (!strcmp(u->state, "ready")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_READY));
    } else if (!strcmp(u->state, "streaming")) {
        if (u->rate > 0)
            snprintf(sub, sizeof(sub), TR(STR_HOME_STATUS_PLAY_KHZ_FMT), (u->rate + 500) / 1000);
        else
            snprintf(sub, sizeof(sub), "%s", TR(STR_PAGE_PLAYING));
    } else if (!strcmp(u->state, "disconnected")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_DISC));
    } else if (!strcmp(u->state, "error")) {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_ERR));
    } else {
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_NOT_ENABLED));
    }
    quick_menu_set_tile_sub(ui->quick, 6, sub);

    /* Tile 7: A2DP sink receiver. */
    const MfBtSinkView *k = &v->btsink;
    if (!strcmp(k->state, "waiting")) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_WAITING));
    else if (!strcmp(k->state, "connecting")) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_CONNECTING));
    else if (!strcmp(k->state, "streaming")) {
        if (k->codec[0]) snprintf(sub, sizeof(sub), TR(STR_HOME_STATUS_RX_FMT), k->codec);
        else snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_RX));
    } else if (!strcmp(k->state, "disconnected")) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_DISC));
    else if (!strcmp(k->state, "error")) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_ERR));
    else snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_OFF));
    quick_menu_set_tile_sub(ui->quick, 7, sub);

    /* Tile 10: AirPlay 2 Sender. */
    const MfAirplayView *a = &v->airplay;
    if (!a->present || !a->available) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_NA));
    else if (a->connecting || !strcmp(a->state, "connecting"))
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_CONNECTING));
    else if (a->scanning || !strcmp(a->state, "scanning"))
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_SCANNING));
    else if (!strcmp(a->state, "starting"))
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_STARTING));
    else if (a->connected) {
        if (a->current_name[0]) snprintf(sub, sizeof(sub), "%s", a->current_name);
        else if (a->codec[0]) snprintf(sub, sizeof(sub), TR(STR_HOME_STATUS_CONN_FMT), a->codec);
        else snprintf(sub, sizeof(sub), "%s", TR(STR_CONNECTED));
    } else if (!strcmp(a->state, "error")) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_CONN_ERR));
    else if (a->enabled) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_ON_DISCONN));
    else if (!v->wifi.connected) snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_NO_WIFI));
    else snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_OFF));
    quick_menu_set_tile_sub(ui->quick, 10, sub);

    /* Tile 11: Sync (Web / REST / MCP service). */
    const MfWebView *w = &v->web;
    if (!w->present || !w->available)
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_NA));
    else if (!v->wifi.connected)
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_NO_WIFI));
    else if (w->lease_active)
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_SYNCING));
    else if (w->running)
        snprintf(sub, sizeof(sub), "%s",
                 TR(!strcmp(w->mode, "tunnel") ? STR_SET_ROOT_WEB_TUNNEL
                                               : STR_SET_ROOT_WEB_LAN));
    else if (!strcmp(w->mode, "lan") || !strcmp(w->mode, "tunnel"))
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_STARTING));
    else
        snprintf(sub, sizeof(sub), "%s", TR(STR_HOME_STATUS_OFF));
    quick_menu_set_tile_sub(ui->quick, 11, sub);
}

static void tick_cb(lv_timer_t *t) {
    PlayerUI *ui = (PlayerUI *)lv_timer_get_user_data(t);
    if (!ui) return;
    statusbar_tick(ui->statusbar);
    lockscreen_tick(ui->lockscreen);
    library_poll(ui);
    settings_ui_tick(ui->settings);
    quick_tiles_refresh(ui);
    if (ui->usbdac && usbdac_ui_is_open(ui->usbdac)) {
        usbdac_ui_tick(ui->usbdac);
        char line[64];
        usbdac_ui_status_line(ui->usbdac, line, sizeof(line));
        statusbar_set_aux(ui->statusbar, line);
    }
    if (ui->btsink && btsink_ui_is_open(ui->btsink)) {
        btsink_ui_tick(ui->btsink);
        char line[64];
        btsink_ui_status_line(ui->btsink, line, sizeof(line));
        statusbar_set_aux(ui->statusbar, line);
    }
}

/* ------------------------------------------------------------------ */
/* settings overlay                                                    */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* USB DAC mode page                                                   */
/* ------------------------------------------------------------------ */

static int ui_battery_cb(void *ctx, int *pct, int *charging, int *mv) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !ui->battery_read) return -1;
    return ui->battery_read(ui->battery_ctx, pct, charging, mv);
}

static void lockscreen_unlock_start_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    statusbar_set_lock_mode(ui->statusbar, 0);
}

static void lockscreen_unlock_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    statusbar_set_lock_mode(ui->statusbar, 0);
    ui_refresh_status(ui);
    if (ui->statusbar) lv_obj_invalidate(statusbar_obj(ui->statusbar));
}

int player_ui_init(PlayerUI *ui, const char *font_path) {
    memset(ui, 0, sizeof(*ui));
    ui->seek_preview_s = -1;
    ui->lockscreen_enabled = 1;
    ui->battery_pct_visible = 1;
    /* The caches start at "unknown" so the first refresh publishes the state
     * the scene has never seen (0 is a valid playing/mode/pct value). */
    ui->home_seen_playing = -1;
    ui->home_seen_mode = -1;
    ui->home_seen_pct = -1;
    ui->home_seen_elapsed = -1;
    g_ui = ui;
    ui_lib_init(music_db_path());
    cover_thumbs_init();
    /* The in-process app owns the core boot; the split shell's daemon does.
     * The UI layer is core-free (ADR-0100 Phase 3e). */
    pull_set(ui->pull, 0);
    ui->home_gpu = 1;
    srand((unsigned)time(NULL));

    ui_fonts_init(&ui->fonts, font_path);

    lv_obj_t *root = lv_obj_create(NULL);
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, UI_SCREEN_W, UI_SCREEN_H);
    lv_obj_set_style_bg_color(root, C_BG, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_screen_load(root);
    ui->root = root;

    StatusBarHooks sbhooks = {
        .on_volume = statusbar_volume_cb,
        .battery = ui_battery_cb,
        .battery_ctx = ui,
        .ctx = ui,
    };
    ui->statusbar = statusbar_create(ui->root, &ui->fonts, &sbhooks);

    ui->content = ui_obj_new(root, 0, UI_STATUS_H, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_add_flag(ui->content, LV_OBJ_FLAG_CLICKABLE);

    ui->player_layer = ui_obj_new(ui->content, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    ui->cover = cover_art_create(ui->player_layer, 16, 16, 168);

    NowPlayingHooks nphooks = {
        .on_toggle = nowplaying_toggle_cb,
        .on_prev = nowplaying_prev_cb,
        .on_next = nowplaying_next_cb,
        .on_list = nowplaying_list_cb,
        .on_mode = nowplaying_mode_cb,
        .on_seek_preview = nowplaying_seek_preview_cb,
        .on_seek_commit = nowplaying_seek_commit_cb,
        .ctx = ui,
    };
    ui->nowplaying = nowplaying_create(ui->player_layer, &ui->fonts, &nphooks);

    QuickMenuHooks qhooks = {
        .on_tile = quick_tile_cb,
        /* The home scene samples LV_STATE_PRESSED per frame, so the press
         * highlight must not hand the surface back to LVGL (ADR-0058). */
        .on_tile_press = NULL,
        .tile_press_ctx = NULL,
        .ctx = ui,
    };
    ui->quick = quick_menu_create(ui->content, &ui->fonts, &qhooks);
    home_tiles_default(&ui->home_tiles);
    if (ui_lib_count() > 0)
        quick_menu_set_track_count(ui->quick, ui_lib_visible_count());
    MiniPlayerHooks mhooks = {
        .on_prev = mini_prev_cb,
        .on_toggle = mini_toggle_cb,
        .on_next = mini_next_cb,
        .ctx = ui,
    };
    ui->mini = mini_player_create(ui->content, &ui->fonts, &mhooks);

    PullParams pp = {
        .content = ui->content,
        .player_layer = ui->player_layer,
        .cover = ui->cover,
        .nowplaying = ui->nowplaying,
        .quick = ui->quick,
        .mini = ui->mini,
        .on_layout = pull_relayout_cb,
        .ctx = ui,
    };
    ui->pull = pull_create(&pp);
    if (ui->pull) pull_attach_tiles(ui->pull, quick_menu_tiles(ui->quick));

    enable_event_bubble(ui->content);

    VolumeHooks vhooks = {
        .get = volume_get_cb,
        .set = volume_set_cb,
        .adjust = volume_adjust_cb,
        .fader_get = volume_fader_get_cb,
        .fader_set = volume_fader_set_cb,
        .mix_active = volume_mix_active_cb,
        .trim_db_x100 = volume_trim_cb,
        .ext_trim_db_x100 = volume_ext_trim_cb,
        .toggle_loudness = volume_toggle_loudness_cb,
        .get_level = volume_level_cb,
        .clip_take = volume_clip_cb,
        .ext_name = volume_ext_name_cb,
        .ctx = ui,
    };
    ui->volume_pop = volume_pop_create(ui->root, &ui->fonts, &vhooks);
    if (ui->volume_pop) overlay_tex_register(volume_pop_obj(ui->volume_pop));

    PlaylistHooks phooks = {
        .sync = playlist_sync_cb,
        .count = playlist_count_cb,
        .position = playlist_pos_cb,
        .track_at = playlist_track_at_cb,
        .is_custom = playlist_custom_cb,
        .label = playlist_label_cb,
        .has_origin = playlist_has_origin_cb,
        .jump_origin = playlist_jump_origin_cb,
        .play_track = playlist_play_cb,
        .track_info = playlist_track_info_cb,
        .statusbar_version = playlist_statusbar_version_cb,
        .on_open = playlist_on_open_cb,
        .on_close = playlist_on_close_cb,
        .ctx = ui,
    };
    ui->playlist = playlist_view_create(ui->content, &ui->fonts, &phooks);

    TrackInfoHooks tihooks = {
        .on_open_artist = trackinfo_open_artist_cb,
        .on_open_album = trackinfo_open_album_cb,
        .on_open_file_dir = trackinfo_open_file_cb,
        .output_bits = ui_audio_output_bit_depth,
        .source_bits = ui_audio_source_bit_depth,
        .on_toast = trackinfo_toast_cb,
        .ctx = ui,
    };
    ui->trackinfo = track_info_create(ui->content, &ui->fonts, &tihooks);
    LockScreenHooks lshooks = {
        .on_unlock_start = lockscreen_unlock_start_cb,
        .on_unlock = lockscreen_unlock_cb,
        .ctx = ui,
    };
    ui->lockscreen = lockscreen_create(ui->content, &ui->fonts, &lshooks);
    if (ui->cover) {
        cover_art_set_long_press_cb(ui->cover, cover_long_press_cb, ui);
        lv_obj_add_event_cb(cover_art_obj(ui->cover), cover_pressed_cb,
                            LV_EVENT_PRESSED, ui);
    }

    ui->toast = toast_create(ui->root, &ui->fonts);
    if (ui->toast) overlay_tex_register(toast_obj(ui->toast));

    VisualizerHooks vishooks = {
        .get_playback = visualizer_get_playback_cb,
        .on_enter = visualizer_enter_cb,
        .on_exit = visualizer_exit_cb,
        .display_paused = visualizer_display_paused_cb,
        .get_options = visualizer_get_options_cb,
        .ctx = ui,
    };
    ui->visualizer = visualizer_ui_create(ui->root, &ui->fonts, &vishooks);

    update_mode_ui(ui);
    ui_volume_refresh(ui);
    apply_track(ui);
    ui_refresh_play(ui);
    ui_refresh_progress(ui);
    statusbar_tick(ui->statusbar);
    pull_set(ui->pull, pull_value(ui->pull));

    ui->tick_timer = lv_timer_create(tick_cb, 1000, ui);
    ui->audio_timer = lv_timer_create(audio_tick_cb, 100, ui);
    return 0;
}

void player_ui_start_scan(PlayerUI *ui) {
    if (!ui) return;
    if (ui_lib_rescan() == 0) {
        statusbar_scan_begin(ui->statusbar);
    }
}

void player_ui_rescan(PlayerUI *ui) {
    if (!ui) return;
    if (ui_lib_rescan() == 0) {
        statusbar_scan_begin(ui->statusbar);
    }
}

void player_ui_set_pull(PlayerUI *ui, double pull) {
    if (!ui) return;
    pull_set(ui->pull, pull);
}

/* Home fallback is the three-breakpoint player (compact/expanded/mini): the
 * LVGL path keeps 30 fps.  The GPU home scene paces itself at 60 fps and sets
 * display_set_gpu_render(), which makes the app loop park this refresh timer
 * at 1000 ms for as long as the scene owns the surface.  Every full-content
 * overlay/browser/settings/USB DAC page targets 60 fps, as do the volume
 * popover and toast.  The main loop applies this whenever page_depth or those
 * overlays change. */
int player_ui_target_refresh_ms(const PlayerUI *ui) {
    if (!ui) return 33;
    if (lockscreen_is_open(ui->lockscreen)) return 16;
    if (visualizer_ui_wants_max_fps(ui->visualizer)) return 1;
    if (ui->page_depth > 0) return 16;
    if (track_info_wants_fast_refresh(ui->trackinfo)) return 16;
    if (track_info_is_open(ui->trackinfo)) return 1000;
    if (volume_pop_is_open(ui->volume_pop)) return 16;
    if (web_confirm_ui_is_open(ui->web_confirm)) return 16;
    if (bt_addon_ui_is_open(ui->bt_addon)) return 16;
    if (dsp_addon_ui_is_open(ui->dsp_addon)) return 16;
    if (toast_visible(ui->toast)) return 16;
    return 33;
}

void player_ui_play_index(PlayerUI *ui, int idx) {
    if (!ui) return;
    ui_playlist_order_reset(ui);
    ui_play_index(ui, idx);
}

void player_ui_prepare_index(PlayerUI *ui, int idx) {
    ui_select_index(ui, idx, 0);
}

void player_ui_open_playlist(PlayerUI *ui) {
    playlist_view_open(ui->playlist);
}

void player_ui_open_trackinfo(PlayerUI *ui) {
    if (!ui || !ui->trackinfo) return;
    const MfView *v = ui_view(ui);
    if (!v || v->playback.song < 0) return;
    const MfTrackInfo *t = ui_lib_borrow(v->playback.song);
    if (t) track_info_open(ui->trackinfo, t);
}

void player_ui_lock(PlayerUI *ui) {
    if (!ui || !ui->lockscreen) return;
    /* Release every GPU scene and fullscreen/transient sheet before showing
     * the lock screen; otherwise an active GPU sheet (trackinfo, browser
     * drawer) or fullscreen visualizer keeps owning the framebuffer while the
     * invisible lockscreen overlay swallows all touch input. */
    if (track_info_is_open(ui->trackinfo)) track_info_close(ui->trackinfo);
    if (visualizer_ui_is_fullscreen(ui->visualizer))
        visualizer_ui_close_full(ui->visualizer);
    if (volume_pop_is_open(ui->volume_pop)) volume_pop_close(ui->volume_pop);
    if (gpu_home_active()) home_gpu_stop(ui);
    if (gpu_panel_active()) {
        if (gpu_panel_is_sheet()) {
            gpu_panel_close();
            display_set_gpu_render(0);
            gpu_scene_release(GPU_SCENE_PANEL);
            if (ui->browser) browser_ui_sheet_gpu_abandoned(ui->browser);
        } else {
            settings_gpu_stop(ui);
        }
    }
    if (ui->browser) browser_ui_set_modal(ui->browser, 1);
    if (ui->playlist) playlist_view_set_modal(ui->playlist, 1);
    statusbar_set_lock_mode(ui->statusbar, 1);
    lockscreen_show(ui->lockscreen);
    ui_refresh_status(ui);
    display_force_redraw();
}

void player_ui_unlock(PlayerUI *ui) {
    if (!ui || !ui->lockscreen) return;
    lockscreen_hide(ui->lockscreen);
    statusbar_set_lock_mode(ui->statusbar, 0);
    ui_refresh_status(ui);
}

int player_ui_is_locked(const PlayerUI *ui) {
    return ui && lockscreen_is_open(ui->lockscreen);
}

void player_ui_debug_scan_indicator(PlayerUI *ui, int x) {
    if (!ui) return;
    statusbar_scan_debug(ui->statusbar, x);
}

int player_ui_visualizer_keep_screen_on(const PlayerUI *ui) {
    return ui && visualizer_ui_keep_screen_on(ui->visualizer);
}

void player_ui_open_visualizer(PlayerUI *ui) {
    if (!ui || !ui->visualizer) return;
    /* Exclusive USB DAC / BT sink owns the output, so the local tap carries
     * silence.  In a mix session the local stream is still mixed in and its
     * tap is live, so the fullscreen visualizer stays available
     * (2026-11-24 review AUD-06). */
    if (ui_audio_external_output_active() && !ui_mix_is_open()) {
        ui_show_toast(ui, TR(STR_UI_VIS_EXT_BUSY));
        return;
    }
    if (ui->eq && eq_ui_is_open(ui->eq)) eq_ui_close(ui->eq);
    visualizer_ui_open_chooser(ui->visualizer);
}

void player_ui_debug_visualizer(PlayerUI *ui, const char *state) {
    if (!ui || !ui->visualizer) return;
    visualizer_ui_set_demo(ui->visualizer, state);
}

void player_ui_debug_visualizer_fps(PlayerUI *ui, const char *state, int high_fps) {
    if (!ui || !ui->visualizer) return;
    visualizer_ui_set_demo(ui->visualizer, state);
    visualizer_ui_set_bench_fps(ui->visualizer, high_fps);
}

/* The song-info sheet clears its open flag as soon as the close animation
 * starts.  Restarting the GPU scene at that instant would freeze the sheet
 * mid-slide (LVGL flushes are skipped while a scene owns the surface), so
 * wait for the 180 ms close animation as well. */

/* Close the PCM before mem without losing the paused position.  The audible
 * position can be up to one UI tick fresher than playback.elapsed. */
void player_ui_suspend_audio(PlayerUI *ui) {
    if (!ui) return;
}

void player_ui_key(PlayerUI *ui, int keycode) {
    if (!ui) return;
    LOG_I("key", "code=%d\n", keycode);
    switch (keycode) {
    case 164: /* KEY_PLAYPAUSE (host/evdev-inject) */
    case 28:  /* KEY_ENTER: icx_key physical play/pause */
        LOG_I("media", "play/pause code=%d\n", keycode);
        player_ui_toggle_play(ui);
        break;
    case 163: /* KEY_NEXTSONG (host/evdev-inject) */
    case 106: /* KEY_RIGHT: icx_key physical next */
        LOG_I("media", "next code=%d\n", keycode);
        player_ui_next(ui, 1);
        break;
    case 165: /* KEY_PREVIOUSSONG (host/evdev-inject) */
    case 105: /* KEY_LEFT: icx_key physical prev */
        LOG_I("media", "prev code=%d\n", keycode);
        player_ui_next(ui, -1);
        break;
    case 115:
    case 114: {
        int dir = keycode == 115 ? 1 : -1;
        /* Focus model (ADR-0091 D7): while the volume popup is open the keys
         * drive the focused fader; closed, they mean "master". */
        if (ui->volume_pop && volume_pop_key(ui->volume_pop, dir)) break;
        LOG_I("volume", "key %d step=%d\n", keycode, ui_volume_state_step());
        volume_adjust_cb(ui, dir);
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* power shutdown dialog                                               */
/* ------------------------------------------------------------------ */

/* Debug/--dump hook: open or close the volume popover. */
int player_ui_popover_open(void) {
    return g_ui && g_ui->volume_pop && volume_pop_is_open(g_ui->volume_pop);
}

lv_obj_t *player_ui_statusbar_obj(void) {
    return (g_ui && g_ui->statusbar) ? statusbar_obj(g_ui->statusbar) : NULL;
}

int player_ui_status_animating(void) {
    if (!g_ui) return 0;
    return statusbar_scanning(g_ui->statusbar);
}

void player_ui_rescan_test(void) {
    if (g_ui) player_ui_rescan(g_ui);
}

void player_ui_power_test(void) {
    if (g_ui) player_ui_power_dialog(g_ui, 1);
}

void player_ui_toast_test(void) {
    if (g_ui) ui_show_toast(g_ui, TR(STR_UI_TOAST_TEST));
}

void player_ui_volume_pop_open(void) {
    if (g_ui && g_ui->volume_pop) volume_pop_open(g_ui->volume_pop);
}

void player_ui_volume_pop(PlayerUI *ui, int open) {
    if (!ui) return;
    if (open) volume_pop_open(ui->volume_pop);
    else volume_pop_close(ui->volume_pop);
}

void player_ui_destroy(PlayerUI *ui) {
    ui_volume_state_flush();
    /* Same debounce as the power path: the last fader drag may still be in
     * memory (P2-04). */
    ui_audio_settings_flush();
    /* The daemon owns the USB DAC / receiver modes; dropping the client is
     * enough. */
    ui_audio_external_output_end();
    ui_audio_stop();
    /* pid 1 sends SIGTERM for stop/restart and the theme/font switch re-execs:
     * both land here, so the measuring thread has to go with the audio engine
     * (2026-11-26 F-04). */
    ui_loudness_shutdown();
    if (!ui) return;
    ui_lib_shutdown();
    if (ui->tick_timer) {
        lv_timer_delete(ui->tick_timer);
        ui->tick_timer = NULL;
    }
    if (ui->audio_timer) {
        lv_timer_delete(ui->audio_timer);
        ui->audio_timer = NULL;
    }
    if (ui->visualizer) {
        visualizer_ui_destroy(ui->visualizer);
        ui->visualizer = NULL;
    }
    if (ui->eq) {
        eq_ui_destroy(ui->eq);
        ui->eq = NULL;
    }
    toast_destroy(ui->toast);
    ui->toast = NULL;
    pull_destroy(ui->pull);
    ui->pull = NULL;
    if (ui->browser) {
        browser_ui_destroy(ui->browser);
        ui->browser = NULL;
    }
    if (ui->settings) {
        settings_ui_destroy(ui->settings);
        ui->settings = NULL;
    }
    if (ui->usbdac) {
        usbdac_ui_destroy(ui->usbdac);
        ui->usbdac = NULL;
    }
    if (ui->btsink) {
        btsink_ui_destroy(ui->btsink);
        ui->btsink = NULL;
    }
    if (ui->power_dialog) {
        power_ui_destroy(ui->power_dialog);
        ui->power_dialog = NULL;
    }
    if (ui->web_confirm) {
        web_confirm_ui_destroy(ui->web_confirm);
        ui->web_confirm = NULL;
    }
    if (ui->bt_addon) {
        bt_addon_ui_destroy(ui->bt_addon);
        ui->bt_addon = NULL;
    }
    if (ui->dsp_addon) {
        dsp_addon_ui_destroy(ui->dsp_addon);
        ui->dsp_addon = NULL;
    }
    if (ui->mini) {
        mini_player_destroy(ui->mini);
        ui->mini = NULL;
    }
    if (ui->quick) {
        quick_menu_destroy(ui->quick);
        ui->quick = NULL;
    }
    if (ui->nowplaying) {
        nowplaying_destroy(ui->nowplaying);
        ui->nowplaying = NULL;
    }
    if (ui->statusbar) {
        statusbar_destroy(ui->statusbar);
        ui->statusbar = NULL;
    }
    if (ui->playlist) {
        playlist_view_destroy(ui->playlist);
        ui->playlist = NULL;
    }
    if (ui->lockscreen) {
        lockscreen_destroy(ui->lockscreen);
        ui->lockscreen = NULL;
    }
    if (ui->trackinfo) {
        track_info_destroy(ui->trackinfo);
        ui->trackinfo = NULL;
    }
    /* Rows have released their cache pins above; stop the decoder before the
     * widgets and their image descriptors disappear. */
    cover_thumbs_shutdown();
    if (ui->volume_pop) {
        volume_pop_destroy(ui->volume_pop);
        ui->volume_pop = NULL;
    }
    if (ui->root) {
        lv_obj_delete(ui->root);
        ui->root = NULL;
    }
    ui_fonts_destroy(&ui->fonts);
    g_ui = NULL;
}
