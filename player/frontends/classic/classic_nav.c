// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_nav.c - menu stack, wheel/key routing, and scrub/volume timers. */
#include "classic_nav.h"

#include <stdio.h>
#include <string.h>

#include "classic_i18n.h"
#include "classic_library.h"

#define NAV_SCRUB_STEP_MS   3000
#define NAV_SCRUB_COMMIT_MS 320u
#define NAV_VOL_POPUP_MS    1800u
#define NAV_BADGE_MS        900u

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
}

void classic_nav_toast_err(ClassicApp *app, const char *what, MfError err,
                           uint32_t now_ms) {
    if (err == MF_OK) return;
    char msg[112];
    snprintf(msg, sizeof(msg), "%s: %s", what, mf_error_name(err));
    classic_toast(app, msg, now_ms, 2400u);
}

bool classic_nav_setting_bool(const MfClient *mf, const char *key) {
    const MfSettingsSchema *s = mf ? mf_settings_schema(mf) : NULL;
    if (!s || !s->present || !key) return false;
    for (int i = 0; i < s->count && i < MF_MAX_SETTINGS; i++) {
        if (strcmp(s->items[i].key, key) == 0)
            return s->items[i].value != 0;
    }
    return false;
}

static void begin_slide_anim(ClassicApp *app, int dir, uint32_t now_ms) {
    /* On the GPU path `lcd_swap_pending` flips the double-buffered LCD texture
     * in O(1) without touching the CPU.  On the SW fallback we snapshot lcd_buf. */
    if (app->anim_prev_lcd && app->lcd_buf) {
        memcpy(app->anim_prev_lcd, app->lcd_buf,
               (size_t)CLASSIC_LCD_W * (size_t)CLASSIC_LCD_H * 4u);
    }
    app->lcd_swap_pending = true;
    app->anim_dir = dir;
    app->anim_start_ms = now_ms;
}

void classic_nav_push(ClassicApp *app, ClassicScreenKind kind,
                      const char *title, const char *arg, const char *arg2,
                      uint32_t now_ms) {
    if (app->depth >= CLASSIC_STACK_MAX) app->depth = CLASSIC_STACK_MAX - 1;
    begin_slide_anim(app, +1, now_ms);
    ClassicNavFrame *f = &app->stack[app->depth++];
    memset(f, 0, sizeof(*f));
    f->kind = kind;
    copy_str(f->title, sizeof(f->title), title);
    copy_str(f->arg, sizeof(f->arg), arg);
    copy_str(f->arg2, sizeof(f->arg2), arg2);
    if (kind == SCR_PLAYLIST_TRACKS && arg && arg[0])
        (void)mf_lib_playlist_tracks_request(app->mf, arg);
    if (kind == SCR_NOW_PLAYING) {
        app->np_mode = NP_BAR_PROGRESS;
        app->np_return_mode = NP_BAR_PROGRESS;
        app->scrub_active = false;
    }
    if (kind == SCR_COVERFLOW) {
        app->cf_flipped = false;
        app->cf_flip_t = 0.0f;
        app->cf_track_sel = 0;
        app->cf_track_scroll = 0;
        app->cf_last_ms = now_ms;
        app->cf_card_dirty = true;
        int init_idx = 0;
        if (app->lib && app->lib->album_count > 0 && app->mf) {
            const char *cur_alb = mf_view(app->mf)->playback.album;
            if (cur_alb[0]) {
                for (int i = 0; i < app->lib->album_count; i++) {
                    if (strcmp(app->lib->albums[i].name, cur_alb) == 0) {
                        init_idx = i;
                        break;
                    }
                }
            }
        }
        app->cf_target = init_idx;
        app->cf_pos = (float)init_idx;
    }
    app->dirty = true;
}

static void pop_screen(ClassicApp *app, uint32_t now_ms) {
    if (app->depth <= 1) return;
    begin_slide_anim(app, -1, now_ms);
    app->depth--;
    app->scrub_active = false;
    app->dirty = true;
}

static void pop_to_root(ClassicApp *app, uint32_t now_ms) {
    if (app->depth > 1) {
        begin_slide_anim(app, -1, now_ms);
        app->depth = 1;
        app->scrub_active = false;
        app->dirty = true;
    } else if (mf_view(app->mf)->playback.song >= 0) {
        classic_nav_push(app, SCR_NOW_PLAYING,
                         classic_tr("正在播放", "Now Playing"), "", "", now_ms);
    }
}

const char *classic_nav_frame_title(const ClassicNavFrame *fr) {
    if (!fr) return "musicOS";
    switch (fr->kind) {
    case SCR_MAIN:        return "musicOS";
    case SCR_MUSIC:       return classic_tr("音乐", "Music");
    case SCR_COVERFLOW:   return classic_tr("封面流", "Cover Flow");
    case SCR_PLAYLISTS:   return classic_tr("播放列表", "Playlists");
    case SCR_ARTISTS:     return classic_tr("艺术家", "Artists");
    case SCR_ALBUMS:      return classic_tr("专辑", "Albums");
    case SCR_SONGS:       return classic_tr("歌曲", "Songs");
    case SCR_QUEUE:       return classic_tr("队列", "Queue");
    case SCR_NOW_PLAYING: return classic_tr("正在播放", "Now Playing");
    case SCR_SETTINGS:    return classic_tr("设置", "Settings");
    case SCR_FOLDERS:
        if (!fr->arg[0]) return classic_tr("文件夹", "Folders");
        if (strcmp(fr->arg, "/contents/Music") == 0)
            return classic_tr("内部存储", "Internal Storage");
        if (strcmp(fr->arg, "/contents_ext/MUSIC") == 0)
            return classic_tr("SD 卡", "SD Card");
        return fr->title[0] ? fr->title : classic_tr("文件夹", "Folders");
    case SCR_PLAYLIST_TRACKS:
        return fr->title[0] ? fr->title : classic_tr("播放列表", "Playlist");
    default:
        return fr->title[0] ? classic_localize_unknown(fr->title) : "musicOS";
    }
}

void classic_nav_init(ClassicApp *app) {
    app->depth = 1;
    memset(&app->stack[0], 0, sizeof(app->stack[0]));
    app->stack[0].kind = SCR_MAIN;
    copy_str(app->stack[0].title, sizeof(app->stack[0].title), "musicOS");
    app->np_mode = NP_BAR_PROGRESS;
    app->np_return_mode = NP_BAR_PROGRESS;
    app->dirty = true;
}

void classic_nav_goto(ClassicApp *app, ClassicScreenKind kind, uint32_t now_ms) {
    classic_nav_init(app);
    if (kind == SCR_MAIN) return;
    ClassicNavFrame tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.kind = kind;
    classic_nav_push(app, kind, classic_nav_frame_title(&tmp), "", "", now_ms);
    app->anim_dir = 0;
    app->lcd_swap_pending = false;
}

void classic_nav_clamp(ClassicApp *app) {
    ClassicNavFrame *fr = classic_top(app);
    int n = classic_nav_row_count(app);
    if (n <= 0) {
        fr->sel = 0;
        fr->scroll = 0;
        return;
    }
    if (fr->sel < 0) fr->sel = 0;
    if (fr->sel >= n) fr->sel = n - 1;
    if (fr->sel < fr->scroll) fr->scroll = fr->sel;
    if (fr->sel >= fr->scroll + CLASSIC_LIST_ROWS)
        fr->scroll = fr->sel - CLASSIC_LIST_ROWS + 1;
    if (fr->scroll < 0) fr->scroll = 0;
    int max_scroll = n - CLASSIC_LIST_ROWS;
    if (max_scroll < 0) max_scroll = 0;
    if (fr->scroll > max_scroll) fr->scroll = max_scroll;
}

static void handle_now_playing_center(ClassicApp *app, uint32_t now_ms) {
    const MfView *v = mf_view(app->mf);
    if (app->np_mode == NP_BAR_SCRUB && app->scrub_active) {
        MfOpId op = 0;
        classic_nav_toast_err(app, classic_tr("跳转", "seek"),
                              mf_cmd_seek_ms(app->mf, app->scrub_ms, &op),
                              now_ms);
        app->scrub_active = false;
        app->np_mode = NP_BAR_PROGRESS;
        app->dirty = true;
        return;
    }
    app->np_mode = (ClassicNpBarMode)((app->np_mode + 1) % 4);
    app->np_return_mode = app->np_mode;
    app->np_vol_until_ms = 0;
    if (app->np_mode == NP_BAR_SCRUB) {
        app->scrub_ms = v->playback.position_ms;
        app->scrub_active = false;
    }
    app->dirty = true;
}

static void handle_power_dialog_action(ClassicApp *app,
                                       const ClassicWheelAction *act,
                                       uint32_t now_ms) {
    MfOpId op = 0;
    if (act->kind == CW_ACT_SCROLL || act->kind == CW_ACT_LCD_SCROLL) {
        app->power_dialog_sel += act->delta > 0 ? 1 : -1;
        if (app->power_dialog_sel < 0) app->power_dialog_sel = 0;
        if (app->power_dialog_sel > 2) app->power_dialog_sel = 2;
        app->dirty = true;
    } else if (act->kind == CW_ACT_CENTER) {
        if (app->power_dialog_sel == 0)
            classic_nav_toast_err(app, classic_tr("关机", "poweroff"),
                                  mf_system_shutdown(app->mf, false, &op),
                                  now_ms);
        else if (app->power_dialog_sel == 1)
            classic_nav_toast_err(app, classic_tr("重启", "reboot"),
                                  mf_system_shutdown(app->mf, true, &op),
                                  now_ms);
        app->power_dialog_open = false;
        (void)mf_power_dialog_closed(app->mf, &op);
        app->dirty = true;
    } else if (act->kind == CW_ACT_MENU || act->kind == CW_ACT_LCD_SWIPE_BACK) {
        app->power_dialog_open = false;
        (void)mf_power_dialog_closed(app->mf, &op);
        app->dirty = true;
    }
}

static void handle_coverflow_action(ClassicApp *app,
                                    const ClassicWheelAction *act,
                                    uint32_t now_ms) {
    int count = app->lib ? app->lib->album_count : 0;
    switch (act->kind) {
    case CW_ACT_MENU:
        if (app->cf_flipped) {
            app->cf_flipped = false;
            app->cf_last_ms = now_ms;
            app->wheel_dirty = true;
        } else {
            pop_screen(app, now_ms);
        }
        break;
    case CW_ACT_MENU_LONG:
        app->cf_flipped = false;
        pop_to_root(app, now_ms);
        break;
    case CW_ACT_CENTER:
        if (count <= 0) break;
        if (!app->cf_flipped) {
            app->cf_flipped = true;
            app->cf_track_sel = 0;
            app->cf_track_scroll = 0;
            app->cf_card_dirty = true;
            app->cf_last_ms = now_ms;
            app->wheel_dirty = true;
        } else {
            classic_nav_play_cf_track(app, now_ms);
        }
        break;
    case CW_ACT_SCROLL:
    case CW_ACT_LCD_SCROLL:
    case CW_ACT_LCD_SCROLL_X:
        if (count <= 0) break;
        if (app->cf_flipped) {
            app->cf_track_sel += act->delta;
            if (app->cf_track_sel < 0) app->cf_track_sel = 0;
            app->cf_card_dirty = true;
            app->wheel_dirty = true;
        } else {
            app->cf_target += act->delta;
            if (app->cf_target < 0) app->cf_target = 0;
            if (app->cf_target >= count) app->cf_target = count - 1;
            app->cf_last_ms = now_ms;
            app->dirty = true;
            app->wheel_dirty = true;
        }
        break;
    case CW_ACT_LCD_TAP:
        if (act->y < CLASSIC_BODY_Y) {
            if (app->cf_flipped) {
                app->cf_flipped = false;
                app->wheel_dirty = true;
            } else {
                pop_screen(app, now_ms);
            }
            break;
        }
        if (count <= 0) break;
        if (app->cf_flipped) {
            /* Card spans approximately center 360x244 inside 460x268 stage. */
            int card_y0 = CLASSIC_BODY_Y + 46;
            int row_h = 40;
            int rel = (act->y - card_y0) / row_h;
            if (act->y < CLASSIC_BODY_Y + 44) {
                app->cf_flipped = false;
                app->wheel_dirty = true;
            } else if (rel >= 0 && rel < 5) {
                app->cf_track_sel = app->cf_track_scroll + rel;
                classic_nav_play_cf_track(app, now_ms);
            }
        } else {
            int cx = CLASSIC_LCD_X + CLASSIC_LCD_W / 2;
            if (act->x < cx - 88) {
                if (app->cf_target > 0) {
                    app->cf_target--;
                    app->cf_last_ms = now_ms;
                    app->dirty = true;
                    app->wheel_dirty = true;
                }
            } else if (act->x > cx + 88) {
                if (app->cf_target + 1 < count) {
                    app->cf_target++;
                    app->cf_last_ms = now_ms;
                    app->dirty = true;
                    app->wheel_dirty = true;
                }
            } else {
                app->cf_flipped = true;
                app->cf_track_sel = 0;
                app->cf_track_scroll = 0;
                app->cf_card_dirty = true;
                app->cf_last_ms = now_ms;
                app->wheel_dirty = true;
            }
        }
        break;
    default: break;
    }
}

void classic_nav_handle_action(ClassicApp *app, const ClassicWheelAction *act,
                               uint32_t now_ms) {
    if (!app || !act || act->kind == CW_ACT_NONE) return;
    if (app->power_dialog_open) {
        handle_power_dialog_action(app, act, now_ms);
        return;
    }

    ClassicNavFrame *fr = classic_top(app);
    MfOpId op = 0;

    if (fr->kind == SCR_COVERFLOW &&
        act->kind != CW_ACT_PLAY && act->kind != CW_ACT_PREV &&
        act->kind != CW_ACT_NEXT) {
        handle_coverflow_action(app, act, now_ms);
        return;
    }

    switch (act->kind) {
    case CW_ACT_PLAY:
        classic_nav_toast_err(app, classic_tr("播放", "play"),
                              mf_cmd_toggle(app->mf, &op), now_ms);
        break;
    case CW_ACT_PREV:
        classic_nav_toast_err(app, classic_tr("上一首", "prev"),
                              mf_cmd_prev(app->mf, &op), now_ms);
        break;
    case CW_ACT_NEXT:
        classic_nav_toast_err(app, classic_tr("下一首", "next"),
                              mf_cmd_next(app->mf, &op), now_ms);
        break;
    case CW_ACT_MENU:
    case CW_ACT_LCD_SWIPE_BACK:
        pop_screen(app, now_ms);
        break;
    case CW_ACT_MENU_LONG:
        pop_to_root(app, now_ms);
        break;
    case CW_ACT_CENTER:
        if (fr->kind == SCR_NOW_PLAYING)
            handle_now_playing_center(app, now_ms);
        else
            classic_nav_activate_row(app, now_ms);
        break;
    case CW_ACT_SCROLL:
    case CW_ACT_LCD_SCROLL:
        if (fr->kind == SCR_NOW_PLAYING) {
            const MfView *v = mf_view(app->mf);
            if (app->np_mode == NP_BAR_SCRUB) {
                int64_t dur = v->playback.duration_ms;
                if (dur > 0) {
                    app->scrub_ms += (int64_t)act->delta * NAV_SCRUB_STEP_MS;
                    if (app->scrub_ms < 0) app->scrub_ms = 0;
                    if (app->scrub_ms > dur) app->scrub_ms = dur;
                    app->scrub_active = true;
                    app->scrub_last_ms = now_ms;
                    app->dirty = true;
                }
            } else {
                int nv = v->volume.value + act->delta * 2;
                if (nv < 0) nv = 0;
                if (nv > 120) nv = 120;
                classic_nav_toast_err(app, classic_tr("音量", "volume"),
                                      mf_cmd_set_volume(app->mf, nv, &op),
                                      now_ms);
                if (app->np_mode != NP_BAR_VOLUME)
                    app->np_return_mode = app->np_mode;
                app->np_mode = NP_BAR_VOLUME;
                app->np_vol_until_ms = now_ms + NAV_VOL_POPUP_MS;
                app->dirty = true;
            }
        } else {
            fr->sel += act->delta;
            classic_nav_clamp(app);
            if (act->fast && (fr->kind == SCR_SONGS || fr->kind == SCR_ARTISTS ||
                              fr->kind == SCR_ALBUMS)) {
                char lbl[96], sub[16], val[16];
                classic_nav_row_info(app, fr->sel, lbl, sizeof(lbl), sub,
                                     sizeof(sub), val, sizeof(val), NULL, NULL);
                classic_lib_initial(lbl, app->fast_badge);
                app->fast_badge_until_ms = now_ms + NAV_BADGE_MS;
            }
            app->dirty = true;
        }
        break;
    case CW_ACT_LCD_TAP:
        if (fr->kind == SCR_MAIN && act->x >= CLASSIC_LCD_X + CLASSIC_LCD_W / 2) {
            if (app->mf && mf_view(app->mf)->playback.song >= 0)
                classic_nav_push(app, SCR_NOW_PLAYING,
                                 classic_tr("正在播放", "Now Playing"), "", "",
                                 now_ms);
            break;
        }
        if (act->y < CLASSIC_BODY_Y) {
            if (app->depth > 1) pop_screen(app, now_ms);
            break;
        }
        if (fr->kind == SCR_NOW_PLAYING) {
            if (act->y >= CLASSIC_BODY_Y + 250)
                handle_now_playing_center(app, now_ms);
            else
                classic_nav_toast_err(app, classic_tr("播放", "play"),
                                      mf_cmd_toggle(app->mf, &op), now_ms);
            break;
        }
        {
            int rel = (act->y - CLASSIC_BODY_Y) / CLASSIC_LIST_ROW_H;
            int idx = fr->scroll + rel;
            if (rel >= 0 && rel < CLASSIC_LIST_ROWS &&
                idx < classic_nav_row_count(app)) {
                fr->sel = idx;
                classic_nav_clamp(app);
                classic_nav_activate_row(app, now_ms);
            }
        }
        break;
    default: break;
    }
}

void classic_nav_handle_key(ClassicApp *app, uint32_t keycode, uint32_t now_ms) {
    MfOpId op = 0;
    ClassicWheelAction act;
    memset(&act, 0, sizeof(act));
    switch (keycode) {
    case 164: classic_nav_toast_err(app, classic_tr("播放", "play"), mf_cmd_toggle(app->mf, &op), now_ms); break;
    case 163: classic_nav_toast_err(app, classic_tr("下一首", "next"), mf_cmd_next(app->mf, &op), now_ms); break;
    case 165: classic_nav_toast_err(app, classic_tr("上一首", "prev"), mf_cmd_prev(app->mf, &op), now_ms); break;
    case 115: classic_nav_toast_err(app, classic_tr("音量", "vol"), mf_cmd_step_volume(app->mf, 1, &op), now_ms); break;
    case 114: classic_nav_toast_err(app, classic_tr("音量", "vol"), mf_cmd_step_volume(app->mf, -1, &op), now_ms); break;
    case 103: act.kind = CW_ACT_SCROLL; act.delta = -1; classic_nav_handle_action(app, &act, now_ms); break;
    case 108: act.kind = CW_ACT_SCROLL; act.delta = +1; classic_nav_handle_action(app, &act, now_ms); break;
    case 28:  act.kind = CW_ACT_CENTER; classic_nav_handle_action(app, &act, now_ms); break;
    case 1:   act.kind = CW_ACT_MENU; classic_nav_handle_action(app, &act, now_ms); break;
    default: break;
    }
}

void classic_nav_tick(ClassicApp *app, uint32_t now_ms) {
    if (app->np_mode == NP_BAR_VOLUME && app->np_vol_until_ms &&
        (int32_t)(now_ms - app->np_vol_until_ms) >= 0) {
        app->np_vol_until_ms = 0;
        app->np_mode = app->np_return_mode;
        app->dirty = true;
    }
    if (app->np_mode == NP_BAR_SCRUB && app->scrub_active &&
        (uint32_t)(now_ms - app->scrub_last_ms) >= NAV_SCRUB_COMMIT_MS) {
        MfOpId op = 0;
        classic_nav_toast_err(app, classic_tr("跳转", "seek"),
                              mf_cmd_seek_ms(app->mf, app->scrub_ms, &op),
                              now_ms);
        app->scrub_active = false;
        app->dirty = true;
    }
    if (app->fast_badge_until_ms &&
        (int32_t)(now_ms - app->fast_badge_until_ms) >= 0) {
        app->fast_badge_until_ms = 0;
        app->dirty = true;
    }
    if (app->toast_until_ms && (int32_t)(now_ms - app->toast_until_ms) >= 0) {
        app->toast_until_ms = 0;
        app->dirty = true;
    }
    if (classic_top(app)->kind == SCR_MAIN && app->lib &&
        app->lib->cover_album_count > 1) {
        if (app->showcase_next_ms == 0) {
            app->showcase_prev_idx = app->showcase_idx;
            app->showcase_start_ms = now_ms;
            app->showcase_next_ms = now_ms + 5000u;
        } else if ((int32_t)(now_ms - app->showcase_next_ms) >= 0) {
            app->showcase_prev_idx = app->showcase_idx;
            app->showcase_idx =
                (app->showcase_idx + 1) % app->lib->cover_album_count;
            app->showcase_start_ms = now_ms;
            app->showcase_next_ms = now_ms + 5000u;
            if (!app->gpu) app->dirty = true;
        }
    }
}
