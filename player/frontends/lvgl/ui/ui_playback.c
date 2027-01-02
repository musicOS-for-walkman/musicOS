/* ui_playback.c - the LVGL shell's binding to the headless playback core.
 *
 * ADR-0098 Phase 1 split this file in two: the transport/queue state machine
 * moved to core/{playback,queue}.c, and what remains here is the *screen*
 * side - widget refreshers, the album-art loader, the library poll (which
 * coordinates scan state with the browser and the status bar) and the thin
 * entry points the pages/media keys call.  This file must stay free of
 * domain decisions: if a branch here decides what plays next, it belongs in
 * core/playback.c instead.
 */
#define _GNU_SOURCE
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_module.h"

#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_commands.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_art.h"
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
#include "frontends/lvgl/page/lockscreen.h"
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/page/mini.h"
#include "frontends/lvgl/page/pull.h"
#include "frontends/lvgl/page/toast.h"
#include "frontends/lvgl/ui/gpu_home.h"

#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const MfView *ui_view(PlayerUI *ui) {
    return ui && ui->mf ? mf_view(ui->mf) : NULL;
}


/* ------------------------------------------------------------------ */
/* core hooks: one bitmask callback instead of 8 widget calls          */
/* ------------------------------------------------------------------ */

/* Widget half of the old `apply_track()`: title rows, format markup and the
 * album art all describe the row the core just selected. */
void apply_track(PlayerUI *ui);
void load_album_cover(PlayerUI *ui);

void player_ui_refresh_track(PlayerUI *ui) {
    if (!ui) return;
    apply_track(ui);
    load_album_cover(ui);
}

/* Two other places borrow the picture from page/cover.c: they let go of it
 * before it is freed and take the new one. */
static void show_cover(PlayerUI *ui, int on) {
    lockscreen_set_cover_dsc(ui->lockscreen, on ? cover_art_dsc(ui->cover) : NULL);
    quick_menu_set_cover(ui->quick, on ? cover_art_small_dsc(ui->cover) : NULL);
}

void apply_track(PlayerUI *ui) {
    const MfView *v = ui ? ui_view(ui) : NULL;
    if (!v) return;
    if (v->playback.song < 0) {
        /* The queue/library went empty: drop the old cover and title rows. */
        show_cover(ui, 0);
        cover_art_clear(ui->cover);
        nowplaying_clear(ui->nowplaying);
        lockscreen_set_track(ui->lockscreen, "", "");
        ui->home_seen_pct = -1;
        ui->home_seen_elapsed = -1;
        gpu_home_mark_dirty(GPU_HOME_DIRTY_TRACK);
        return;
    }
    const MfTrackInfo *t = ui_lib_borrow(v->playback.song);
    if (!t) return;
    show_cover(ui, 0);
    cover_art_clear(ui->cover);

    nowplaying_set_track(ui->nowplaying, t->album, t->title, t->artist, t->codec,
                         t->format, (int)(t->duration_ms / 1000));
    char credit[512];
    nowplaying_credit(credit, sizeof(credit), t->artist, t->album);
    lockscreen_set_track(ui->lockscreen, t->title, credit);
    /* The compact/expanded layers are folded away right now, so LVGL emits no
     * invalidation for them; the scene has to be told to pre-warm their
     * textures before the next pull gesture (2026-11-26 GPU-home report). */
    /* New track: the fill, the elapsed label and the mode glyph all change. */
    ui->home_seen_pct = -1;
    ui->home_seen_elapsed = -1;
    /* The track seeds the time left with its full length. */
    ui_refresh_progress(ui);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_TRACK);
    load_album_cover(ui);
    /* Pre-warm the loudness cache for the current track so opening the
     * track-info sheet hits immediately without waiting for an RPC roundtrip. */
    if (t->path[0]) (void)ui_loudness_lookup(t->path, NULL);
}

void load_album_cover(PlayerUI *ui) {
    const MfView *v = ui ? ui_view(ui) : NULL;
    if (!v || v->playback.song < 0) return;
    const MfTrackInfo *t = ui_lib_borrow(v->playback.song);
    if (!t) return;
    uint8_t *data = NULL;
    lv_image_dsc_t dsc;
    if (t->cover[0] && ui_art_load(t->cover, 448, &data, &dsc) == 0) {
        cover_art_set_image(ui->cover, data, &dsc);
        show_cover(ui, 1);
        return;
    }
    /* Split stack: the daemon extracts embedded art for the *track* path, so
     * try it before asking for an exported temp file (media_export_cover is
     * in-process only).  In the in-process player this call just fails and the
     * next branch runs, so the legacy behaviour is unchanged. */
    if (ui_art_load(t->path, 448, &data, &dsc) == 0) {
        cover_art_set_image(ui->cover, data, &dsc);
        show_cover(ui, 1);
        return;
    }
}

/* The split shell has no UI-side core: refresh the widgets from the committed
 * view whenever its commit sequence advances (one call after each mf_tick). */
void player_ui_sync_view(PlayerUI *ui) {
    const MfView *v = ui ? ui_view(ui) : NULL;
    if (!v) return;
    int first = !ui->view_primed;
    ui->view_primed = 1;

    int song = v->playback.song;
    int have_track = song >= 0 && ui_lib_borrow(song) != NULL;
    int lib_gen = (int)v->commit.library_generation;
    int track_changed = song != ui->view_song ||
                        lib_gen != ui->view_lib_gen ||
                        (have_track && !ui->view_have_track) ||
                        (song >= 0 && strcmp(v->playback.path, ui->view_path));
    /* A to-empty transition must clear the cover/title even though
     * apply_track() has no row to render. */
    if (first || track_changed || (ui->view_song >= 0 && song < 0))
        apply_track(ui);

    int playing = v->playback.playing ? 1 : 0;
    int pos_s = v->playback.position_ms / 1000;
    int mode = (int)v->playback.mode;
    int volume = v->volume.value;
    /* Loudness / mix metres live beside the value; refresh when either moves
     * even if the fader value itself does not. */
    int vol_aux = (v->volume.loudness ? 1 : 0) | (v->volume.mix_active ? 2 : 0);
    int queue_changed = v->queue.epoch != ui->view_epoch;
    int status_changed = first || track_changed ||
                         (ui->view_song >= 0 && song < 0) ||
                         playing != ui->view_playing ||
                         mode != ui->view_mode || volume != ui->view_volume ||
                         queue_changed;
    if (first || playing != ui->view_playing) ui_refresh_play(ui);
    int dimmed = v->power.state[0] && strcmp(v->power.state, "active");
    nowplaying_set_dimmed(ui->nowplaying, dimmed);
    settings_ui_set_still(ui->settings,
                          dimmed || lockscreen_is_open(ui->lockscreen));
    if (first || pos_s != ui->view_pos_s) ui_refresh_progress(ui);
    if (status_changed) ui_refresh_status(ui);
    if (first || mode != ui->view_mode) update_mode_ui(ui);
    if (first || volume != ui->view_volume || vol_aux != ui->view_vol_aux)
        ui_volume_refresh(ui);
    if (first || queue_changed || track_changed) {
        char name[MF_MAX_LABEL];
        player_ui_queue_origin_name(ui, name, sizeof(name));
        quick_menu_set_tile_sub(ui->quick, QUICK_TILE_BACK, name);
        gpu_home_mark_dirty(GPU_HOME_DIRTY_QUICK);
    }
    if (first || queue_changed) {
        if (ui->playlist) playlist_view_refresh(ui->playlist);
    }
    ui->view_song = song;
    ui->view_have_track = have_track;
    ui->view_lib_gen = lib_gen;
    snprintf(ui->view_path, sizeof(ui->view_path), "%s", v->playback.path);
    ui->view_playing = playing;
    ui->view_pos_s = pos_s;
    ui->view_mode = mode;
    ui->view_volume = volume;
    ui->view_vol_aux = vol_aux;
    ui->view_epoch = v->queue.epoch;
}

/* ------------------------------------------------------------------ */
/* queue entry points (thin wrappers over core/queue.c)                */
/* ------------------------------------------------------------------ */

void library_sync_order(PlayerUI *ui) {
    (void)ui;   /* the daemon rebuilds the queue order itself */
}

int ui_order_pos(PlayerUI *ui, int song) {
    (void)ui; (void)song;
    return 0;
}

const char *ui_queue_next_path(PlayerUI *ui) {
    (void)ui;
    return NULL;
}

void ui_queue_next(PlayerUI *ui) {
    (void)ui;
}

static void play_index_ref(PlayerUI *ui, int idx) {
    if (!ui || !ui->mf) return;
    MfTrackRef ref;
    MfOpId op = 0;
    if (mf_lib_make_ref(ui->mf, idx, &ref))
        (void)mf_cmd_play_track(ui->mf, &ref, &op);
}

void ui_select_index(PlayerUI *ui, int idx, int autoplay) {
    (void)autoplay;
    play_index_ref(ui, idx);
}

int external_output_blocks_playback(PlayerUI *ui) {
    const MfView *v = ui ? ui_view(ui) : NULL;
    return v && v->route.external ? 1 : 0;
}

void ui_play_index(PlayerUI *ui, int idx) {
    play_index_ref(ui, idx);
}

void ui_playlist_order_reset(PlayerUI *ui) {
    (void)ui;
}

void playlist_order_shuffle_at(PlayerUI *ui, int current, int current_pos) {
    (void)current; (void)current_pos;
    playlist_order_shuffle(ui, current_pos);
}

void playlist_order_shuffle(PlayerUI *ui, int current_pos) {
    (void)current_pos;
    if (ui && ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_set_shuffle(ui->mf, true, &op);
    }
}

void playlist_order_unshuffle(PlayerUI *ui) {
    if (ui && ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_set_shuffle(ui->mf, false, &op);
    }
}

int ui_queue_restore(PlayerUI *ui, const int *base, int base_count, int custom,
                     const char *label, const UiQueueOrigin *origin,
                     uint32_t seed, int swap, int anchor, int current) {
    (void)ui; (void)base; (void)base_count; (void)custom; (void)label;
    (void)origin; (void)seed; (void)swap; (void)anchor; (void)current;
    return 0;   /* the daemon restored the queue before this frontend attached */
}

void ui_play_row(PlayerUI *ui, int row) {
    if (!ui || !ui->mf) return;
    MfTrackRef ref;
    MfOpId op = 0;
    if (mf_queue_make_ref(ui->mf, row, &ref))
        (void)mf_cmd_play_track(ui->mf, &ref, &op);
}

static int mf_queue_set(PlayerUI *ui, const int *indices, int count, int start,
                        const char *label, const UiQueueOrigin *origin,
                        int shuffled) {
    if (!ui || !ui->mf || !indices || count <= 0) return 0;
    MfQueueItem *items = calloc((size_t)count, sizeof(*items));
    if (!items) return 0;
    for (int i = 0; i < count; i++) {
        if (!mf_lib_make_queue_item(ui->mf, indices[i], &items[i])) {
            free(items);
            return 0;
        }
    }
    MfQueueOrigin org, *orgp = NULL;
    if (origin && origin->kind != UI_QUEUE_ORIGIN_NONE) {
        memset(&org, 0, sizeof(org));
        org.kind = origin->kind;
        snprintf(org.arg, sizeof(org.arg), "%s", origin->arg);
        snprintf(org.arg2, sizeof(org.arg2), "%s", origin->arg2);
        org.scroll_y = origin->scroll_y;
        org.parent_scroll_y = origin->parent_scroll_y;
        snprintf(org.trail, sizeof(org.trail), "%s", origin->trail);
        org.focus = origin->focus;
        orgp = &org;
    }
    MfCommitPoint cp = mf_commit_point(ui->mf);
    MfOpId op = 0;
    MfError rc = shuffled
        ? mf_cmd_queue_set_shuffled_origin(ui->mf, &cp, items, count, label,
                                           orgp, &op)
        : mf_cmd_queue_set_origin(ui->mf, &cp, items, count, start, label,
                                  orgp, &op);
    free(items);
    return rc == MF_OK ? 1 : 0;
}

int ui_queue_set(PlayerUI *ui, const int *indices, int count, int start,
                 const char *label, const UiQueueOrigin *origin) {
    if (!ui) return 0;
    return mf_queue_set(ui, indices, count, start, label, origin, 0);
}

int ui_queue_set_shuffled(PlayerUI *ui, const int *indices, int count,
                          const char *label, const UiQueueOrigin *origin) {
    if (!ui) return 0;
    return mf_queue_set(ui, indices, count, 0, label, origin, 1);
}

/* ------------------------------------------------------------------ */
/* transport entry points (thin wrappers over core/playback.c)         */
/* ------------------------------------------------------------------ */

void player_ui_play_audio(PlayerUI *ui, const char *path) {
    (void)ui; (void)path;   /* the daemon-side app opens a debug file */
}

void player_ui_toggle_play(PlayerUI *ui) {
    if (!ui) return;
    if (ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_toggle(ui->mf, &op);
    }
}

void player_ui_next(PlayerUI *ui, int delta) {
    if (!ui) return;
    if (ui->mf) {
        MfOpId op = 0;
        (void)(delta > 0 ? mf_cmd_next(ui->mf, &op)
                         : mf_cmd_prev(ui->mf, &op));
    }
}

/* ------------------------------------------------------------------ */
/* library poll: scan state -> widgets (kept in the shell)             */
/* ------------------------------------------------------------------ */

void library_poll(PlayerUI *ui) {
    if (!ui) return;
    /* Auto-mount is throttled inside storage.c; when it succeeds, rescan so
     * the SD tracks appear without a manual settings visit. */
    if (!ui_lib_scanning() && ui_storage_auto_mount_apply() == 1)
        player_ui_rescan(ui);

    int n = ui_lib_visible_count();
    int scanning = ui_lib_scanning();

    if (scanning && !statusbar_scanning(ui->statusbar)) statusbar_scan_begin(ui->statusbar);
    if (!scanning && statusbar_scanning(ui->statusbar)) statusbar_scan_end(ui->statusbar);

    /* Shell: the daemon owns selection/queue repair; only the widgets follow
     * the replica counters. */
    if (n != ui->lib_last_count) {
        ui->lib_last_count = n;
        quick_menu_set_track_count(ui->quick, n);
        gpu_home_mark_dirty(GPU_HOME_DIRTY_QUICK);
        playlist_view_poll_library(ui->playlist);
        if (scanning) playlist_view_library_changed(ui->playlist);
    }
    if (ui->lib_was_scanning && !scanning) {
        ui_lib_finalize_scan();
        playlist_view_library_changed(ui->playlist);
        if (ui->browser) browser_ui_playlist_index_changed(ui->browser);
        ui_refresh_status(ui);
    }
    ui->lib_last_count = n;
    ui->lib_was_scanning = scanning;
}

/* 10 Hz: widget-side timers first, then the core's audio state machine. */
void audio_tick_cb(lv_timer_t *t) {
    PlayerUI *ui = (PlayerUI *)lv_timer_get_user_data(t);
    if (!ui) return;


    /* Covers load on a worker; rebind the open list when one lands.  This runs
     * before the playback early-returns so a paused browser still updates. */
    if (ui->browser && browser_ui_is_open(ui->browser))
        browser_ui_tick(ui->browser);
    if (playlist_view_is_open(ui->playlist))
        playlist_view_tick(ui->playlist);

    if (ui->mf) player_ui_sync_view(ui);
}
