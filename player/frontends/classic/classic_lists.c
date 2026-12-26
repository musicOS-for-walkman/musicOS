// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_lists.c - list row model, queue dispatch, and settings actions. */
#include "classic_nav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "classic_i18n.h"
#include "classic_library.h"

#define NAV_QUEUE_CAP 2048

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
}

static bool has_now_playing(const ClassicApp *app) {
    return app->mf && mf_view(app->mf)->playback.song >= 0;
}

static const char *repeat_mode_str(MfPlayMode m) {
    if (m == MF_MODE_ONE) return classic_tr("单曲", "One");
    if (m == MF_MODE_PAUSE) return classic_tr("关", "Off");
    return classic_tr("全部", "All");
}

int classic_nav_row_count(ClassicApp *app) {
    ClassicNavFrame *fr = classic_top(app);
    switch (fr->kind) {
    case SCR_MAIN:        return has_now_playing(app) ? 9 : 8;
    case SCR_MUSIC:       return 7;
    case SCR_PLAYLISTS:   return mf_lib_playlist_count(app->mf);
    case SCR_PLAYLIST_TRACKS: {
        int n = mf_lib_playlist_track_count(app->mf, fr->arg);
        return n > 0 ? n : 0;
    }
    case SCR_ARTISTS:     return app->lib ? app->lib->artist_count : 0;
    case SCR_ARTIST_ALBUMS: {
        ClassicAlbum *tmp = (ClassicAlbum *)malloc(sizeof(*tmp) * 256u);
        if (!tmp) return 0;
        int n = classic_lib_albums_for_artist(app->lib, app->mf, fr->arg,
                                              tmp, 256);
        free(tmp);
        return n > 0 ? n + 1 : 1;
    }
    case SCR_ALBUMS:      return app->lib ? app->lib->album_count : 0;
    case SCR_ALBUM_TRACKS: {
        int *idx = (int *)malloc(sizeof(int) * 512u);
        if (!idx) return 0;
        int n = fr->arg[0]
                    ? classic_lib_tracks_for_album(app->lib, app->mf, fr->arg,
                                                   fr->arg2, idx, 512)
                    : classic_lib_tracks_for_artist(app->lib, app->mf,
                                                    fr->arg2, idx, 512);
        free(idx);
        return n;
    }
    case SCR_SONGS:       return app->lib ? app->lib->song_count : 0;
    case SCR_FOLDERS: {
        ClassicFolderEntry *ents =
            (ClassicFolderEntry *)malloc(sizeof(*ents) * CLIB_MAX_FOLDER_ITEMS);
        if (!ents) return 0;
        int n = classic_lib_folder_entries(app->mf, fr->arg, ents,
                                           CLIB_MAX_FOLDER_ITEMS);
        free(ents);
        return n;
    }
    case SCR_QUEUE:       return mf_queue_row_count(app->mf);
    case SCR_SETTINGS:    return 8;
    default:              return 0;
    }
}

void classic_nav_row_info(ClassicApp *app, int row,
                          char *label, size_t lcap,
                          char *sub, size_t scap,
                          char *val, size_t vcap,
                          bool *chevron, bool *is_playing) {
    copy_str(label, lcap, "");
    copy_str(sub, scap, "");
    copy_str(val, vcap, "");
    if (chevron) *chevron = false;
    if (is_playing) *is_playing = false;

    ClassicNavFrame *fr = classic_top(app);
    const MfView *v = mf_view(app->mf);
    int cur_song = v->playback.song;

    switch (fr->kind) {
    case SCR_MAIN: {
        static const char *const kMainZh[] = {
            "音乐", "封面流", "播放列表", "艺术家", "专辑",
            "歌曲", "随机播放歌曲", "设置", "正在播放"
        };
        static const char *const kMainEn[] = {
            "Music", "Cover Flow", "Playlists", "Artists", "Albums",
            "Songs", "Shuffle Songs", "Settings", "Now Playing"
        };
        if (row >= 0 && row < 9) {
            copy_str(label, lcap, classic_tr(kMainZh[row], kMainEn[row]));
            if (chevron) *chevron = (row != 6);
        }
        break;
    }
    case SCR_MUSIC: {
        static const char *const kMusicZh[] = {
            "封面流", "播放列表", "艺术家", "专辑", "歌曲", "文件夹", "队列"
        };
        static const char *const kMusicEn[] = {
            "Cover Flow", "Playlists", "Artists", "Albums",
            "Songs", "Folders", "Queue"
        };
        if (row >= 0 && row < 7) {
            copy_str(label, lcap, classic_tr(kMusicZh[row], kMusicEn[row]));
            if (chevron) *chevron = true;
        }
        break;
    }
    case SCR_PLAYLISTS: {
        MfPlaylistInfo pl;
        if (mf_lib_playlist_at(app->mf, row, &pl)) {
            copy_str(label, lcap,
                     pl.name[0] ? pl.name : classic_tr("播放列表", "Playlist"));
            snprintf(val, vcap, "%d", (int)pl.track_count);
            if (chevron) *chevron = true;
        }
        break;
    }
    case SCR_PLAYLIST_TRACKS: {
        int32_t track_id = -1;
        if (mf_lib_playlist_track_at(app->mf, fr->arg, row, &track_id)) {
            int lib_idx = classic_lib_find_id(app->lib, track_id);
            const MfTrackInfo *t = (lib_idx >= 0) ? mf_lib_row_at(app->mf, lib_idx) : NULL;
            if (t) {
                copy_str(label, lcap, t->title[0] ? t->title : t->path);
                if (t->duration_ms > 0) {
                    int s = (int)(t->duration_ms / 1000);
                    snprintf(val, vcap, "%d:%02d", s / 60, s % 60);
                }
                if (is_playing) *is_playing = (lib_idx == cur_song);
            }
        }
        break;
    }
    case SCR_ARTISTS:
        if (app->lib && row >= 0 && row < app->lib->artist_count) {
            copy_str(label, lcap,
                     classic_localize_unknown(app->lib->artists[row].name));
            snprintf(val, vcap, "%d", (int)app->lib->artists[row].track_count);
            if (chevron) *chevron = true;
        }
        break;
    case SCR_ARTIST_ALBUMS:
        if (row == 0) {
            copy_str(label, lcap, classic_tr("全部歌曲", "All Songs"));
            if (chevron) *chevron = true;
        } else {
            ClassicAlbum *tmp = (ClassicAlbum *)malloc(sizeof(*tmp) * 256u);
            if (tmp) {
                int n = classic_lib_albums_for_artist(app->lib, app->mf,
                                                      fr->arg, tmp, 256);
                if (row - 1 < n) {
                    copy_str(label, lcap,
                             classic_localize_unknown(tmp[row - 1].name));
                    snprintf(val, vcap, "%d", tmp[row - 1].track_count);
                    if (chevron) *chevron = true;
                }
                free(tmp);
            }
        }
        break;
    case SCR_ALBUMS:
        if (app->lib && row >= 0 && row < app->lib->album_count) {
            copy_str(label, lcap,
                     classic_localize_unknown(app->lib->albums[row].name));
            snprintf(val, vcap, "%d", app->lib->albums[row].track_count);
            if (chevron) *chevron = true;
        }
        break;
    case SCR_ALBUM_TRACKS: {
        int *idx = (int *)malloc(sizeof(int) * 512u);
        if (idx) {
            int n = fr->arg[0]
                        ? classic_lib_tracks_for_album(app->lib, app->mf,
                                                       fr->arg, fr->arg2,
                                                       idx, 512)
                        : classic_lib_tracks_for_artist(app->lib, app->mf,
                                                        fr->arg2, idx, 512);
            if (row >= 0 && row < n) {
                const MfTrackInfo *t = mf_lib_row_at(app->mf, idx[row]);
                if (t) {
                    copy_str(label, lcap, t->title[0] ? t->title : t->path);
                    if (t->duration_ms > 0) {
                        int s = (int)(t->duration_ms / 1000);
                        snprintf(val, vcap, "%d:%02d", s / 60, s % 60);
                    }
                    if (is_playing) *is_playing = (idx[row] == cur_song);
                }
            }
            free(idx);
        }
        break;
    }
    case SCR_SONGS:
        if (app->lib && row >= 0 && row < app->lib->song_count) {
            int li = app->lib->songs[row];
            const MfTrackInfo *t = mf_lib_row_at(app->mf, li);
            if (t) {
                copy_str(label, lcap, t->title[0] ? t->title : t->path);
                if (t->duration_ms > 0) {
                    int s = (int)(t->duration_ms / 1000);
                    snprintf(val, vcap, "%d:%02d", s / 60, s % 60);
                }
                if (is_playing) *is_playing = (li == cur_song);
            }
        }
        break;
    case SCR_FOLDERS: {
        ClassicFolderEntry *ents =
            (ClassicFolderEntry *)malloc(sizeof(*ents) * CLIB_MAX_FOLDER_ITEMS);
        if (ents) {
            int n = classic_lib_folder_entries(app->mf, fr->arg, ents,
                                               CLIB_MAX_FOLDER_ITEMS);
            if (row >= 0 && row < n) {
                copy_str(label, lcap, ents[row].name);
                if (chevron) *chevron = ents[row].is_dir;
                if (is_playing && !ents[row].is_dir)
                    *is_playing = (ents[row].lib_index == cur_song);
            }
            free(ents);
        }
        break;
    }
    case SCR_QUEUE: {
        MfQueueRow qr;
        if (mf_queue_row_at(app->mf, row, &qr)) {
            copy_str(label, lcap, qr.title[0] ? qr.title : qr.path);
            if (is_playing) *is_playing = (row == v->queue.pos);
        }
        break;
    }
    case SCR_SETTINGS: {
        static const char *const kSetZh[] = {
            "随机播放", "循环模式", "响度均衡", "高增益",
            "外观", "语言", "重新扫描曲库", "切换到 musicOS"
        };
        static const char *const kSetEn[] = {
            "Shuffle", "Repeat", "Loudness", "High Gain",
            "Appearance", "Language", "Rescan Library", "Switch to musicOS"
        };
        const char *on_s = classic_tr("开", "On");
        const char *off_s = classic_tr("关", "Off");
        if (row >= 0 && row < 8)
            copy_str(label, lcap, classic_tr(kSetZh[row], kSetEn[row]));
        if (row == 0)
            copy_str(val, vcap,
                     v->playback.mode == MF_MODE_SHUFFLE ? on_s : off_s);
        else if (row == 1)
            copy_str(val, vcap, repeat_mode_str(v->playback.mode));
        else if (row == 2)
            copy_str(val, vcap, v->volume.loudness ? on_s : off_s);
        else if (row == 3)
            copy_str(val, vcap,
                     classic_nav_setting_bool(app->mf, "sound.high_gain")
                         ? on_s : off_s);
        else if (row == 4)
            copy_str(val, vcap,
                     app->theme == CLASSIC_THEME_SILVER
                         ? classic_tr("银色", "Silver")
                         : classic_tr("黑色", "Black"));
        else if (row == 5)
            copy_str(val, vcap, classic_i18n_native_name(classic_i18n_lang()));
        else if (row == 6)
            copy_str(val, vcap,
                     v->library.scanning ? classic_tr("扫描中", "Scanning")
                                         : classic_tr("执行", "Run"));
        else if (row == 7 && chevron)
            *chevron = true;
        break;
    }
    default: break;
    }
}

static void queue_indices_and_play(ClassicApp *app, const int *lib_indices,
                                   int count, int start, bool shuffled,
                                   const char *label, uint32_t now_ms) {
    if (count <= 0) {
        classic_toast(app, classic_tr("没有可播放的曲目", "No tracks to play"),
                      now_ms, 2000u);
        return;
    }
    int cap = count < NAV_QUEUE_CAP ? count : NAV_QUEUE_CAP;
    MfQueueItem *items = (MfQueueItem *)calloc((size_t)cap, sizeof(*items));
    if (!items) return;

    int offset = 0;
    if (!shuffled && start >= cap) {
        offset = start - cap / 2;
        if (offset + cap > count) offset = count - cap;
    }
    int n = 0;
    int mapped_start = 0;
    for (int i = offset; i < count && n < cap; i++) {
        if (!mf_lib_make_queue_item(app->mf, lib_indices[i], &items[n]))
            continue;
        if (i == start) mapped_start = n;
        n++;
    }
    if (n > 0) {
        MfCommitPoint cp = mf_commit_point(app->mf);
        MfOpId op = 0;
        MfError err = shuffled
                          ? mf_cmd_queue_set_shuffled(app->mf, &cp, items, n,
                                                      label, &op)
                          : mf_cmd_queue_set(app->mf, &cp, items, n,
                                             mapped_start, label, &op);
        classic_nav_toast_err(app, classic_tr("播放", "play"), err, now_ms);
        if (err == MF_OK)
            classic_nav_push(app, SCR_NOW_PLAYING,
                             classic_tr("正在播放", "Now Playing"), "", "",
                             now_ms);
    }
    free(items);
}

static void activate_settings(ClassicApp *app, int row, uint32_t now_ms) {
    const MfView *v = mf_view(app->mf);
    MfOpId op = 0;
    switch (row) {
    case 0:
        classic_nav_toast_err(
            app, classic_tr("随机播放", "shuffle"),
            mf_cmd_set_shuffle(app->mf, v->playback.mode != MF_MODE_SHUFFLE, &op),
            now_ms);
        break;
    case 1: {
        const char *next = "seq";
        if (v->playback.mode == MF_MODE_SEQ ||
            v->playback.mode == MF_MODE_SHUFFLE) next = "one";
        else if (v->playback.mode == MF_MODE_ONE) next = "pause";
        classic_nav_toast_err(app, classic_tr("循环模式", "repeat"),
                              mf_cmd_set_mode(app->mf, next, &op), now_ms);
        break;
    }
    case 2:
        classic_nav_toast_err(app, classic_tr("响度均衡", "loudness"),
                              mf_cmd_set_loudness(app->mf, !v->volume.loudness, &op),
                              now_ms);
        break;
    case 3: {
        bool on = classic_nav_setting_bool(app->mf, "sound.high_gain");
        classic_nav_toast_err(
            app, classic_tr("高增益", "high gain"),
            mf_cmd_settings_set(app->mf, "sound.high_gain", on ? 0 : 1, &op),
            now_ms);
        break;
    }
    case 4:
        app->theme = (app->theme == CLASSIC_THEME_SILVER)
                         ? CLASSIC_THEME_BLACK
                         : CLASSIC_THEME_SILVER;
        app->body_dirty = true;
        app->dirty = true;
        break;
    case 5: {
        ClassicLang next = (classic_i18n_lang() == CLASSIC_LANG_ZH_CN)
                               ? CLASSIC_LANG_EN_US
                               : CLASSIC_LANG_ZH_CN;
        MfError err = mf_cmd_region_set_locale(app->mf,
                                               classic_i18n_code(next), &op);
        classic_nav_toast_err(app, classic_tr("语言", "language"), err, now_ms);
        if (err == MF_OK) {
            classic_i18n_set_lang(next);
            app->cf_card_dirty = true;
            app->dirty = true;
        }
        break;
    }
    case 6: {
        MfError err = mf_cmd_library_scan(app->mf, &op);
        if (err == MF_OK)
            classic_toast(app, classic_tr("已开始扫描曲库", "Library scan started"),
                          now_ms, 2000u);
        else
            classic_nav_toast_err(app, classic_tr("扫描", "scan"), err, now_ms);
        break;
    }
    case 7: {
        MfError err = mf_system_switch_frontend(app->mf, "shell", &op);
        if (err == MF_OK)
            classic_toast(app, classic_tr("正在切换到 musicOS…",
                                          "Switching to musicOS..."),
                          now_ms, 2500u);
        else
            classic_nav_toast_err(app, classic_tr("切换", "switch"), err, now_ms);
        break;
    }
    default: break;
    }
}

void classic_nav_activate_row(ClassicApp *app, uint32_t now_ms) {
    ClassicNavFrame *fr = classic_top(app);
    int row = fr->sel;

    switch (fr->kind) {
    case SCR_MAIN:
        switch (row) {
        case 0: classic_nav_push(app, SCR_MUSIC, classic_tr("音乐", "Music"), "", "", now_ms); break;
        case 1: classic_nav_push(app, SCR_COVERFLOW, classic_tr("封面流", "Cover Flow"), "", "", now_ms); break;
        case 2: classic_nav_push(app, SCR_PLAYLISTS, classic_tr("播放列表", "Playlists"), "", "", now_ms); break;
        case 3: classic_nav_push(app, SCR_ARTISTS, classic_tr("艺术家", "Artists"), "", "", now_ms); break;
        case 4: classic_nav_push(app, SCR_ALBUMS, classic_tr("专辑", "Albums"), "", "", now_ms); break;
        case 5: classic_nav_push(app, SCR_SONGS, classic_tr("歌曲", "Songs"), "", "", now_ms); break;
        case 6:
            if (app->lib && app->lib->song_count > 0)
                queue_indices_and_play(app, app->lib->songs, app->lib->song_count,
                                       0, true,
                                       classic_tr("随机播放歌曲", "Shuffle Songs"),
                                       now_ms);
            else
                classic_toast(app, classic_tr("曲库为空", "Library is empty"),
                              now_ms, 2000u);
            break;
        case 7: classic_nav_push(app, SCR_SETTINGS, classic_tr("设置", "Settings"), "", "", now_ms); break;
        case 8: classic_nav_push(app, SCR_NOW_PLAYING, classic_tr("正在播放", "Now Playing"), "", "", now_ms); break;
        default: break;
        }
        break;
    case SCR_MUSIC:
        switch (row) {
        case 0: classic_nav_push(app, SCR_COVERFLOW, classic_tr("封面流", "Cover Flow"), "", "", now_ms); break;
        case 1: classic_nav_push(app, SCR_PLAYLISTS, classic_tr("播放列表", "Playlists"), "", "", now_ms); break;
        case 2: classic_nav_push(app, SCR_ARTISTS, classic_tr("艺术家", "Artists"), "", "", now_ms); break;
        case 3: classic_nav_push(app, SCR_ALBUMS, classic_tr("专辑", "Albums"), "", "", now_ms); break;
        case 4: classic_nav_push(app, SCR_SONGS, classic_tr("歌曲", "Songs"), "", "", now_ms); break;
        case 5: classic_nav_push(app, SCR_FOLDERS, classic_tr("文件夹", "Folders"), "", "", now_ms); break;
        case 6: classic_nav_push(app, SCR_QUEUE, classic_tr("队列", "Queue"), "", "", now_ms); break;
        default: break;
        }
        break;
    case SCR_PLAYLISTS: {
        MfPlaylistInfo pl;
        if (mf_lib_playlist_at(app->mf, row, &pl))
            classic_nav_push(app, SCR_PLAYLIST_TRACKS,
                             pl.name[0] ? pl.name
                                        : classic_tr("播放列表", "Playlist"),
                             pl.path, "", now_ms);
        break;
    }
    case SCR_PLAYLIST_TRACKS: {
        int n = mf_lib_playlist_track_count(app->mf, fr->arg);
        if (n <= 0 || row >= n) break;
        int *idx = (int *)malloc(sizeof(int) * (size_t)n);
        if (!idx) break;
        int got = 0, start = 0;
        for (int i = 0; i < n; i++) {
            int32_t tid = -1;
            if (!mf_lib_playlist_track_at(app->mf, fr->arg, i, &tid)) continue;
            int li = classic_lib_find_id(app->lib, tid);
            if (li >= 0) {
                if (i == row) start = got;
                idx[got++] = li;
            }
        }
        queue_indices_and_play(app, idx, got, start, false, fr->title, now_ms);
        free(idx);
        break;
    }
    case SCR_ARTISTS:
        if (app->lib && row >= 0 && row < app->lib->artist_count)
            classic_nav_push(app, SCR_ARTIST_ALBUMS, app->lib->artists[row].name,
                             app->lib->artists[row].name, "", now_ms);
        break;
    case SCR_ARTIST_ALBUMS:
        if (row == 0) {
            classic_nav_push(app, SCR_ALBUM_TRACKS, fr->arg, "", fr->arg, now_ms);
        } else {
            ClassicAlbum *tmp = (ClassicAlbum *)malloc(sizeof(*tmp) * 256u);
            if (tmp) {
                int n = classic_lib_albums_for_artist(app->lib, app->mf,
                                                      fr->arg, tmp, 256);
                if (row - 1 < n)
                    classic_nav_push(app, SCR_ALBUM_TRACKS, tmp[row - 1].name,
                                     tmp[row - 1].name, fr->arg, now_ms);
                free(tmp);
            }
        }
        break;
    case SCR_ALBUMS:
        if (app->lib && row >= 0 && row < app->lib->album_count)
            classic_nav_push(app, SCR_ALBUM_TRACKS, app->lib->albums[row].name,
                             app->lib->albums[row].name, "", now_ms);
        break;
    case SCR_ALBUM_TRACKS: {
        int *idx = (int *)malloc(sizeof(int) * 512u);
        if (!idx) break;
        int n = fr->arg[0]
                    ? classic_lib_tracks_for_album(app->lib, app->mf, fr->arg,
                                                   fr->arg2, idx, 512)
                    : classic_lib_tracks_for_artist(app->lib, app->mf,
                                                    fr->arg2, idx, 512);
        if (row >= 0 && row < n)
            queue_indices_and_play(app, idx, n, row, false,
                                   classic_localize_unknown(fr->title), now_ms);
        free(idx);
        break;
    }
    case SCR_SONGS:
        if (app->lib && row >= 0 && row < app->lib->song_count)
            queue_indices_and_play(app, app->lib->songs, app->lib->song_count,
                                   row, false, classic_tr("歌曲", "Songs"),
                                   now_ms);
        break;
    case SCR_FOLDERS: {
        ClassicFolderEntry *ents =
            (ClassicFolderEntry *)malloc(sizeof(*ents) * CLIB_MAX_FOLDER_ITEMS);
        if (!ents) break;
        int n = classic_lib_folder_entries(app->mf, fr->arg, ents,
                                           CLIB_MAX_FOLDER_ITEMS);
        if (row >= 0 && row < n) {
            if (ents[row].is_dir) {
                classic_nav_push(app, SCR_FOLDERS, ents[row].name,
                                 ents[row].full_path, "", now_ms);
            } else {
                int *idx = (int *)malloc(sizeof(int) * (size_t)n);
                if (idx) {
                    int got = 0, start = 0;
                    for (int i = 0; i < n; i++) {
                        if (!ents[i].is_dir && ents[i].lib_index >= 0) {
                            if (i == row) start = got;
                            idx[got++] = ents[i].lib_index;
                        }
                    }
                    queue_indices_and_play(app, idx, got, start, false,
                                           fr->title, now_ms);
                    free(idx);
                }
            }
        }
        free(ents);
        break;
    }
    case SCR_QUEUE: {
        MfTrackRef ref;
        if (mf_queue_make_ref(app->mf, row, &ref)) {
            MfOpId op = 0;
            MfError err = mf_cmd_play_track(app->mf, &ref, &op);
            classic_nav_toast_err(app, classic_tr("播放", "play"), err, now_ms);
            if (err == MF_OK)
                classic_nav_push(app, SCR_NOW_PLAYING,
                                 classic_tr("正在播放", "Now Playing"), "", "",
                                 now_ms);
        }
        break;
    }
    case SCR_SETTINGS:
        activate_settings(app, row, now_ms);
        break;
    default: break;
    }
}

void classic_nav_play_cf_track(ClassicApp *app, uint32_t now_ms) {
    if (!app->lib || app->cf_target < 0 || app->cf_target >= app->lib->album_count)
        return;
    const ClassicAlbum *alb = &app->lib->albums[app->cf_target];
    int *idx = (int *)malloc(sizeof(int) * 256u);
    if (!idx) return;
    int n = classic_lib_tracks_for_album(app->lib, app->mf, alb->name, "",
                                         idx, 256);
    if (n > 0) {
        int start = app->cf_track_sel;
        if (start < 0) start = 0;
        if (start >= n) start = n - 1;
        queue_indices_and_play(app, idx, n, start, false,
                               classic_localize_unknown(alb->name), now_ms);
    }
    free(idx);
}
