// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_render.c - 245-PPI Classic LCD rasterizer (GPU & SW shared). */
#include "classic_render.h"

#include <stdio.h>
#include <string.h>

#include "classic_art.h"
#include "classic_font.h"
#include "classic_gfx.h"
#include "classic_i18n.h"
#include "classic_library.h"
#include "classic_nav.h"

#define SW_ANIM_DUR_MS 180u

static void fmt_time_ms(int64_t ms, bool neg, char *out, size_t cap) {
    if (ms < 0) ms = 0;
    int s = (int)(ms / 1000);
    int m = s / 60;
    int sec = s % 60;
    if (m >= 60)
        snprintf(out, cap, "%s%d:%02d:%02d", neg ? "-" : "", m / 60, m % 60, sec);
    else
        snprintf(out, cap, "%s%d:%02d", neg ? "-" : "", m, sec);
}

static void draw_centered_clamped(ClassicFont *f, ClassicCanvas *c,
                                  int x, int w, int y, int px,
                                  uint32_t col, const char *txt) {
    int tw = classic_font_measure(f, px, txt);
    if (tw <= w)
        classic_font_draw_center(f, c, x + w / 2, y, px, col, txt);
    else
        classic_font_draw(f, c, x, y, px, col, txt, w);
}

static void draw_status_bar(ClassicApp *app, ClassicCanvas *c) {
    const MfView *v = mf_view(app->mf);
    ClassicNavFrame *fr = classic_top(app);
    bool split = (fr->kind == SCR_MAIN);
    int w = split ? (CLASSIC_LCD_W / 2) : CLASSIC_LCD_W;

    cg_gloss_bar(c, 0, 0, w, CLASSIC_BAR_H,
                 cg_rgb(248, 250, 253), cg_rgb(228, 232, 239),
                 cg_rgb(212, 217, 226), cg_rgb(232, 236, 242));
    cg_hline(c, 0, CLASSIC_BAR_H - 1, w, cg_rgb(156, 164, 176));
    if (split)
        cg_vline(c, w - 1, 0, CLASSIC_BAR_H, cg_rgb(148, 156, 168));

    int right_x = w - 10;
    int batt_x = right_x - 36;
    cg_icon_battery(c, batt_x, 12,
                    v->power.present ? v->power.battery_capacity : 100,
                    v->power.present && v->power.charging);
    right_x = batt_x - 8;

    if (v->playback.song >= 0) {
        int px = right_x - 16;
        if (v->playback.playing)
            cg_icon_play(c, px, 13, 16, cg_rgb(38, 120, 220));
        else
            cg_icon_pause(c, px, 13, 16, cg_rgb(66, 118, 178));
        right_x = px - 8;
    }

    const char *badge = NULL;
    uint32_t badge_col = cg_rgb(46, 118, 214);
    if (!split) {
        if (v->sync_state != MF_SYNC_ONLINE) {
            badge = classic_tr("同步", "SYNC");
            badge_col = cg_rgb(200, 120, 30);
        } else if (v->airplay.present && v->airplay.connected) {
            badge = "AP";
        } else if (v->bt.present && v->bt.source_connected) {
            badge = "BT";
        }
    }
    if (badge) {
        classic_font_set_bold(app->font, true);
        int bw = classic_font_measure(app->font, 13, badge) + 12;
        int bx = right_x - bw;
        cg_round_rect(c, bx, 10, bw, 22, 6, badge_col);
        classic_font_draw_center(app->font, c, bx + bw / 2, 14, 13,
                                 cg_rgb(255, 255, 255), badge);
        right_x = bx - 8;
    }

    const char *title = classic_nav_frame_title(fr);
    int max_tw = right_x - 14;
    if (max_tw < 32) max_tw = 32;
    classic_font_set_bold(app->font, true);
    classic_font_draw(app->font, c, 12, 10, 20,
                      cg_rgb(20, 24, 32), title, max_tw);
    classic_font_set_bold(app->font, false);
}

static void draw_list_rows(ClassicApp *app, ClassicCanvas *c,
                           int rx, int ry, int rw, int rh) {
    ClassicNavFrame *fr = classic_top(app);
    classic_nav_clamp(app);
    int total = classic_nav_row_count(app);

    cg_fill_rect(c, rx, ry, rw, rh, cg_rgb(255, 255, 255));
    if (total <= 0) {
        const char *empty = (fr->kind == SCR_PLAYLIST_TRACKS)
                                ? classic_tr("正在加载曲目…", "Loading tracks...")
                                : classic_tr("暂无内容", "No items");
        classic_font_draw_center(app->font, c, rx + rw / 2, ry + rh / 2 - 12,
                                 20, cg_rgb(120, 128, 140), empty);
        return;
    }

    bool has_sb = (total > CLASSIC_LIST_ROWS);
    int content_w = has_sb ? (rw - 12) : rw;

    for (int i = 0; i < CLASSIC_LIST_ROWS; i++) {
        int idx = fr->scroll + i;
        if (idx >= total) break;
        int y = ry + i * CLASSIC_LIST_ROW_H;
        bool sel = (idx == fr->sel);
        bool is_main = (fr->kind == SCR_MAIN);

        if (sel) {
            cg_gloss_bar(c, rx, y, content_w, CLASSIC_LIST_ROW_H,
                         cg_rgb(96, 174, 248), cg_rgb(48, 134, 232),
                         cg_rgb(26, 110, 214), cg_rgb(44, 128, 228));
            cg_hline(c, rx, y, content_w, cg_rgb(38, 114, 206));
            cg_hline(c, rx, y + CLASSIC_LIST_ROW_H - 1, content_w,
                     cg_rgb(20, 92, 186));
        } else if (!is_main) {
            cg_hline(c, rx + 12, y + CLASSIC_LIST_ROW_H - 1, content_w - 18,
                     cg_rgb(236, 239, 244));
        }

        char label[128], sub[96], val[48];
        bool chev = false, playing = false;
        classic_nav_row_info(app, idx, label, sizeof(label), sub, sizeof(sub),
                             val, sizeof(val), &chev, &playing);

        int text_x = rx + 14;
        if (playing) {
            cg_icon_play(c, text_x, y + 20, 14,
                         sel ? cg_rgb(255, 255, 255) : cg_rgb(36, 118, 218));
            text_x += 20;
        }

        int right_x = rx + content_w - 12;
        if (chev && (!is_main || sel)) {
            cg_icon_chevron(c, right_x - 11, y + 20, 14,
                            sel ? cg_rgb(255, 255, 255) : cg_rgb(156, 164, 176));
            right_x -= 19;
        }
        if (val[0]) {
            classic_font_set_bold(app->font, sel);
            uint32_t vc = sel ? cg_rgb(238, 246, 255) : cg_rgb(102, 112, 126);
            classic_font_draw_right(app->font, c, right_x, y + 18, 17, vc, val);
            right_x -= classic_font_measure(app->font, 17, val) + 12;
        }

        int max_lw = right_x - text_x;
        if (max_lw < 24) max_lw = 24;
        uint32_t lc = sel ? cg_rgb(255, 255, 255) : cg_rgb(22, 26, 34);
        (void)sub;
        classic_font_set_bold(app->font, true);
        classic_font_draw(app->font, c, text_x, y + 15, 22, lc, label, max_lw);
        classic_font_set_bold(app->font, false);
    }

    if (has_sb) {
        int sbx = rx + rw - 10;
        cg_fill_rect(c, sbx, ry + 2, 8, rh - 4, cg_rgb(240, 242, 246));
        cg_vline(c, sbx, ry, rh, cg_rgb(218, 222, 228));
        int track_h = rh - 8;
        int thumb_h = (track_h * CLASSIC_LIST_ROWS) / total;
        if (thumb_h < 26) thumb_h = 26;
        int max_sc = total - CLASSIC_LIST_ROWS;
        int thumb_y = ry + 4 + (max_sc > 0 ? ((track_h - thumb_h) * fr->scroll) / max_sc : 0);
        cg_round_rect(c, sbx + 1, thumb_y, 6, thumb_h, 3, cg_rgb(142, 156, 176));
    }
}

static void draw_main_split(ClassicApp *app, ClassicCanvas *c) {
    int half = CLASSIC_LCD_W / 2;
    int by = CLASSIC_BAR_H;
    int bh = CLASSIC_BODY_H;

    draw_list_rows(app, c, 0, by, half, bh);

    /* Right full-height album showcase pane (0..CLASSIC_LCD_H; GPU draws
     * animated cover-crop + crossfade on top; SW fallback draws static art). */
    int rw = CLASSIC_LCD_W - half;
    cg_vgrad_rect(c, half, 0, rw, CLASSIC_LCD_H,
                  cg_rgb(24, 28, 36), cg_rgb(10, 12, 16));
    if (!app->gpu) {
        const MfView *v = mf_view(app->mf);
        const char *src = NULL;
        if (classic_top(app)->sel == 8 && v->playback.song >= 0 && v->playback.path[0])
            src = v->playback.path;
        else if (!classic_lib_showcase(app->lib, app->showcase_idx, &src, NULL, NULL) &&
                 v->playback.song >= 0 && v->playback.path[0])
            src = v->playback.path;
        ClassicArtImage img;
        if (src && classic_art_get(app->art, app->mf, src, 256, &img))
            cg_blit_scaled(c, img.pixels, img.w, img.h, half, 0, rw, CLASSIC_LCD_H);
        else
            cg_draw_cover_placeholder(c, half + (rw - 180) / 2,
                                      (CLASSIC_LCD_H - 180) / 2, 180, true);
        cg_vline(c, half, 0, CLASSIC_LCD_H, cg_rgb(12, 14, 18));
        cg_vline(c, half + 1, 0, CLASSIC_LCD_H, cg_rgba(0, 0, 0, 120));
        cg_vline(c, half + 2, 0, CLASSIC_LCD_H, cg_rgba(0, 0, 0, 60));
    }
}

static void draw_aqua_bar_refl(ClassicCanvas *c, int bx, int by, int bw, int bh,
                               int fw, bool scrub) {
    cg_vgrad_rect(c, bx, by, bw, bh, cg_rgb(218, 224, 232), cg_rgb(246, 248, 252));
    cg_rect_outline(c, bx, by, bw, bh, cg_rgb(186, 194, 206));
    if (fw > 2) {
        if (fw > bw - 2) fw = bw - 2;
        if (scrub) {
            cg_gloss_bar(c, bx + 1, by + 1, fw, bh - 2,
                         cg_rgb(150, 214, 255), cg_rgb(76, 162, 244),
                         cg_rgb(44, 134, 230), cg_rgb(90, 174, 248));
        } else {
            cg_gloss_bar(c, bx + 1, by + 1, fw, bh - 2,
                         cg_rgb(134, 206, 255), cg_rgb(56, 148, 242),
                         cg_rgb(26, 118, 224), cg_rgb(72, 166, 248));
        }
    }
    /* Subtle glass floor reflection directly under the progress bar */
    cg_vgrad_rect(c, bx, by + bh + 1, bw, 11,
                  cg_rgb(235, 239, 245), cg_rgb(255, 255, 255));
    if (fw > 2)
        cg_vgrad_rect(c, bx + 1, by + bh + 1, fw, 11,
                      cg_rgb(198, 224, 252), cg_rgb(255, 255, 255));
    if (scrub) {
        cg_icon_diamond(c, bx + fw, by + bh / 2, 11, cg_rgb(28, 116, 222));
        cg_icon_diamond(c, bx + fw, by + bh / 2, 7, cg_rgb(174, 226, 255));
    }
}

static void draw_np_bottom_bar(ClassicApp *app, ClassicCanvas *c,
                               const MfView *v, const MfTrackInfo *cur_t) {
    int x = 14;
    int w = CLASSIC_LCD_W - 28;
    int y = CLASSIC_BAR_H + 270;

    if (app->np_mode == NP_BAR_INFO) {
        cg_round_rect(c, x, y - 20, w, 64, 9, cg_rgba(24, 30, 40, 232));
        cg_rect_outline(c, x + 1, y - 19, w - 2, 62, cg_rgba(255, 255, 255, 28));
        char l1[96], l2[96] = "";
        snprintf(l1, sizeof(l1), "%s", classic_tr("空闲", "Idle"));
        if (cur_t) {
            snprintf(l1, sizeof(l1), "%s  %d.%dkHz / %dbit",
                     cur_t->codec[0] ? cur_t->codec : "PCM",
                     cur_t->sample_rate / 1000,
                     (cur_t->sample_rate % 1000) / 100,
                     cur_t->bit_depth > 0 ? cur_t->bit_depth : 16);
            double lufs = 0.0;
            int lr = mf_loudness_lookup(app->mf, cur_t->path, &lufs);
            const char *rt = v->airplay.connected ? "AirPlay"
                           : v->bt.source_connected ? classic_tr("蓝牙", "Bluetooth")
                           : classic_tr("耳机", "Headphone");
            if (lr == 0)
                snprintf(l2, sizeof(l2), "%s %.1f LUFS  |  %s",
                         classic_tr("响度", "Loudness"), lufs, rt);
            else if (lr == 1)
                snprintf(l2, sizeof(l2), "%s  |  %s",
                         classic_tr("响度：读取中…", "Loudness: reading..."), rt);
            else
                snprintf(l2, sizeof(l2), "%s  |  %s",
                         classic_tr("响度：未分析", "Loudness: unanalyzed"), rt);
        }
        classic_font_set_bold(app->font, true);
        classic_font_draw(app->font, c, x + 14, y - 11, 16,
                          cg_rgb(240, 245, 252), l1, w - 28);
        classic_font_set_bold(app->font, false);
        classic_font_draw(app->font, c, x + 14, y + 14, 15,
                          cg_rgb(168, 182, 202), l2, w - 28);
        return;
    }

    classic_font_set_bold(app->font, true);
    if (app->np_mode == NP_BAR_VOLUME) {
        int vol = v->volume.value;
        if (vol < 0) vol = 0;
        if (vol > 120) vol = 120;
        bool hg = classic_nav_setting_bool(app->mf, "sound.high_gain");
        char vr[16];
        snprintf(vr, sizeof(vr), "%d%s", vol, hg ? "H" : "");
        const char *vlbl = classic_tr("音量", "VOL");
        classic_font_draw(app->font, c, x, y + 1, 18, cg_rgb(24, 28, 36), vlbl, 64);
        classic_font_draw_right(app->font, c, x + w, y + 1, 18,
                                hg ? cg_rgb(196, 98, 22) : cg_rgb(24, 28, 36), vr);
        int lw_v = classic_font_measure(app->font, 18, vlbl) + 12;
        int rw_v = classic_font_measure(app->font, 18, vr) + 12;
        int bx = x + lw_v;
        int bw = w - lw_v - rw_v;
        if (bw > 40) draw_aqua_bar_refl(c, bx, y, bw, 20, (bw * vol) / 120, false);
        classic_font_set_bold(app->font, false);
        return;
    }

    int64_t dur = v->playback.duration_ms;
    int64_t pos = (app->np_mode == NP_BAR_SCRUB) ? app->scrub_ms
                                                 : v->playback.position_ms;
    if (pos < 0) pos = 0;
    if (dur > 0 && pos > dur) pos = dur;

    char t_l[24], t_r[24];
    fmt_time_ms(pos, false, t_l, sizeof(t_l));
    fmt_time_ms(dur > pos ? dur - pos : 0, true, t_r, sizeof(t_r));
    classic_font_draw(app->font, c, x, y + 1, 18, cg_rgb(20, 24, 32), t_l, 84);
    classic_font_draw_right(app->font, c, x + w, y + 1, 18,
                            cg_rgb(20, 24, 32), t_r);

    int lw_t = classic_font_measure(app->font, 18, t_l) + 12;
    int rw_t = classic_font_measure(app->font, 18, t_r) + 12;
    if (lw_t < 58) lw_t = 58;
    if (rw_t < 64) rw_t = 64;
    int bx = x + lw_t;
    int bw = w - lw_t - rw_t;
    int fw = (dur > 0 && bw > 0) ? (int)((int64_t)bw * pos / dur) : 0;
    if (bw > 40)
        draw_aqua_bar_refl(c, bx, y, bw, 20, fw, app->np_mode == NP_BAR_SCRUB);
    classic_font_set_bold(app->font, false);
}

static void draw_now_playing(ClassicApp *app, ClassicCanvas *c) {
    const MfView *v = mf_view(app->mf);
    int by = CLASSIC_BAR_H;
    int lw = CLASSIC_LCD_W;
    int bh = CLASSIC_BODY_H;

    cg_fill_rect(c, 0, by, lw, bh, cg_rgb(255, 255, 255));

    const MfTrackInfo *cur_t =
        (v->playback.song >= 0) ? mf_lib_row_at(app->mf, v->playback.song) : NULL;

    int csz = 184;
    int cx = 14;
    int cy = by + 16;
    /* In GPU mode, classic_cf_draw_np_gl renders the 3D tilted album cover +
     * perspective floor reflection directly over this left stage. */
    if (!app->gpu) {
        ClassicArtImage img;
        const char *src = v->playback.path[0] ? v->playback.path : NULL;
        if (src && classic_art_get(app->art, app->mf, src, 256, &img)) {
            cg_blit_scaled(c, img.pixels, img.w, img.h, cx, cy, csz, csz);
            cg_rect_outline(c, cx, cy, csz, csz, cg_rgba(0, 0, 0, 56));
            cg_blit_reflection(c, img.pixels, img.w, img.h,
                               cx, cy + csz + 1, csz, 40, 88);
        } else {
            cg_draw_cover_placeholder(c, cx, cy, csz, false);
        }
    }

    int tx = 210;
    int tw = lw - tx - 14;
    const char *title = v->playback.title[0] ? v->playback.title
                                             : classic_tr("未播放", "Not Playing");
    classic_font_set_bold(app->font, true);
    int used_h = classic_font_draw_wrap(app->font, c, tx, by + 48, 24, 29,
                                        cg_rgb(16, 20, 26), title, tw, 2);
    int ay = by + 54 + used_h;
    if (v->playback.artist[0]) {
        classic_font_draw(app->font, c, tx, ay, 20, cg_rgb(86, 94, 106),
                          classic_localize_unknown(v->playback.artist), tw);
        ay += 28;
    }
    if (v->playback.album[0]) {
        classic_font_draw(app->font, c, tx, ay, 19, cg_rgb(86, 94, 106),
                          classic_localize_unknown(v->playback.album), tw);
        ay += 32;
    }
    if (v->queue.count > 0) {
        char qidx[48];
        if (classic_i18n_lang() == CLASSIC_LANG_EN_US)
            snprintf(qidx, sizeof(qidx), "%d of %d",
                     v->queue.pos + 1, v->queue.count);
        else
            snprintf(qidx, sizeof(qidx), "第 %d / %d 首",
                     v->queue.pos + 1, v->queue.count);
        classic_font_draw(app->font, c, tx, ay, 19,
                          cg_rgb(22, 26, 34), qidx, tw - 54);
        if (v->playback.mode == MF_MODE_SHUFFLE ||
            v->playback.mode == MF_MODE_ONE) {
            const char *m = (v->playback.mode == MF_MODE_SHUFFLE)
                                ? classic_tr("随机", "SHUF")
                                : classic_tr("单曲", "RPT1");
            classic_font_draw_right(app->font, c, lw - 14, ay + 2, 15,
                                    cg_rgb(36, 116, 214), m);
        }
    }
    classic_font_set_bold(app->font, false);

    draw_np_bottom_bar(app, c, v, cur_t);
}

static void draw_overlays(ClassicApp *app, ClassicCanvas *c, uint32_t now_ms) {
    if (app->fast_badge_until_ms && app->fast_badge[0] &&
        (int32_t)(app->fast_badge_until_ms - now_ms) > 0) {
        int bsz = 94;
        int bx = (CLASSIC_LCD_W - bsz) / 2;
        int by = CLASSIC_BAR_H + (CLASSIC_BODY_H - bsz) / 2;
        cg_round_rect(c, bx, by, bsz, bsz, 16, cg_rgba(16, 20, 28, 218));
        classic_font_draw_center(app->font, c, bx + bsz / 2, by + 24, 44,
                                 cg_rgb(255, 255, 255), app->fast_badge);
    }

    if (app->power_dialog_open) {
        cg_blend_rect(c, 0, 0, CLASSIC_LCD_W, CLASSIC_LCD_H,
                      cg_rgba(10, 12, 16, 155));
        int mw = 340, mh = 214;
        int mx = (CLASSIC_LCD_W - mw) / 2;
        int my = (CLASSIC_LCD_H - mh) / 2;
        cg_round_rect(c, mx, my, mw, mh, 14, cg_rgba(24, 28, 36, 244));
        cg_rect_outline(c, mx + 1, my + 1, mw - 2, mh - 2,
                        cg_rgba(255, 255, 255, 36));
        classic_font_draw_center(app->font, c, mx + mw / 2, my + 16, 20,
                                 cg_rgb(240, 244, 250),
                                 classic_tr("电源", "Power"));
        static const char *const kPowZh[3] = { "关机", "重启", "取消" };
        static const char *const kPowEn[3] = { "Power Off", "Reboot", "Cancel" };
        for (int i = 0; i < 3; i++) {
            int ry = my + 54 + i * 48;
            bool sel = (i == app->power_dialog_sel);
            if (sel)
                cg_round_vgrad(c, mx + 18, ry, mw - 36, 40, 8,
                               cg_rgb(86, 164, 244), cg_rgb(28, 110, 214));
            classic_font_draw_center(app->font, c, mx + mw / 2, ry + 10, 19,
                                     sel ? cg_rgb(255, 255, 255)
                                         : cg_rgb(200, 208, 220),
                                     classic_tr(kPowZh[i], kPowEn[i]));
        }
    }

    if (app->toast_until_ms && app->toast[0] &&
        (int32_t)(app->toast_until_ms - now_ms) > 0) {
        int tw = classic_font_measure(app->font, 17, app->toast) + 32;
        if (tw > CLASSIC_LCD_W - 24) tw = CLASSIC_LCD_W - 24;
        int tx = (CLASSIC_LCD_W - tw) / 2;
        int ty = CLASSIC_LCD_H - 50;
        cg_round_rect(c, tx, ty, tw, 38, 19, cg_rgba(18, 22, 30, 232));
        classic_font_draw_center(app->font, c, tx + tw / 2, ty + 10, 17,
                                 cg_rgb(246, 248, 252), app->toast);
    }
}

void classic_render_bake_body(ClassicApp *app) {
    cg_bake_shell(app->body_bg, &app->layout, app->theme);
    ClassicCanvas bc;
    cg_init(&bc, app->body_bg, app->layout.panel_w, app->layout.panel_h);
    int mid_r = (app->layout.wheel_r_out + app->layout.wheel_r_in) / 2;
    uint32_t mcol = (app->theme == CLASSIC_THEME_BLACK)
                        ? cg_rgb(214, 220, 228)
                        : cg_rgb(104, 110, 120);
    classic_font_set_bold(app->font, true);
    classic_font_draw_center(app->font, &bc, app->layout.wheel_cx,
                             app->layout.wheel_cy - mid_r - 11, 20,
                             mcol, "MENU");
    classic_font_set_bold(app->font, false);
}

static void draw_coverflow_stage(ClassicApp *app, ClassicCanvas *c) {
    int by = CLASSIC_BAR_H;
    int lw = CLASSIC_LCD_W;
    int bh = CLASSIC_BODY_H;

    /* Dark studio backdrop with perspective glossy floor horizon */
    int hy = by + 184;
    cg_vgrad_rect(c, 0, by, lw, hy - by, cg_rgb(30, 36, 48), cg_rgb(10, 12, 18));
    cg_vgrad_rect(c, 0, hy, lw, by + bh - hy, cg_rgb(15, 19, 27), cg_rgb(4, 5, 8));
    cg_hline(c, 0, hy, lw, cg_rgba(255, 255, 255, 14));

    if (!app->lib || app->lib->album_count <= 0) {
        classic_font_set_bold(app->font, true);
        classic_font_draw_center(app->font, c, lw / 2, by + bh / 2 - 12, 20,
                                 cg_rgb(140, 148, 162),
                                 classic_tr("暂无专辑", "No albums"));
        classic_font_set_bold(app->font, false);
        return;
    }
    int idx = app->cf_target;
    if (idx < 0) idx = 0;
    if (idx >= app->lib->album_count) idx = app->lib->album_count - 1;
    const ClassicAlbum *alb = &app->lib->albums[idx];

    classic_font_set_bold(app->font, true);
    draw_centered_clamped(app->font, c, 14, lw - 28, CLASSIC_LCD_H - 54,
                          19, cg_rgb(246, 248, 254),
                          classic_localize_unknown(alb->name));
    classic_font_set_bold(app->font, false);
    draw_centered_clamped(app->font, c, 14, lw - 28, CLASSIC_LCD_H - 28,
                          15, cg_rgb(158, 168, 184),
                          classic_localize_unknown(alb->artist));
}

void classic_render_lcd(ClassicApp *app, uint32_t now_ms) {
    ClassicCanvas c;
    cg_init(&c, app->lcd_buf, CLASSIC_LCD_W, CLASSIC_LCD_H);
    draw_status_bar(app, &c);

    ClassicScreenKind kind = classic_top(app)->kind;
    if (kind == SCR_MAIN)
        draw_main_split(app, &c);
    else if (kind == SCR_COVERFLOW)
        draw_coverflow_stage(app, &c);
    else if (kind == SCR_NOW_PLAYING)
        draw_now_playing(app, &c);
    else
        draw_list_rows(app, &c, 0, CLASSIC_BAR_H, CLASSIC_LCD_W, CLASSIC_BODY_H);

    draw_overlays(app, &c, now_ms);
}

bool classic_render_frame_sw(ClassicApp *app, uint32_t now_ms) {
    size_t npx = (size_t)app->layout.panel_w * (size_t)app->layout.panel_h;
    if (app->body_dirty) {
        classic_render_bake_body(app);
        app->body_dirty = false;
    }
    if (app->dirty || app->lcd_swap_pending) {
        classic_render_lcd(app, now_ms);
        app->dirty = false;
        app->lcd_swap_pending = false;
    }
    memcpy(app->fb, app->body_bg, npx * 4u);

    ClassicCanvas c;
    cg_init(&c, app->fb, app->layout.panel_w, app->layout.panel_h);
    float glow_alpha = 0.0f;
    bool anim_more = false;
    if (app->wheel_glow_until_ms &&
        (int32_t)(app->wheel_glow_until_ms - now_ms) > 0) {
        glow_alpha = (float)(app->wheel_glow_until_ms - now_ms) / 220.0f;
        if (glow_alpha > 1.0f) glow_alpha = 1.0f;
        anim_more = true;
    }
    cg_draw_wheel_feedback(&c, &app->layout, app->theme, app->pressed_zone,
                           app->wheel_glow_angle, glow_alpha);

    int shift = 0;
    bool sliding = false;
    if (app->anim_dir && app->anim_prev_lcd) {
        uint32_t el = now_ms - app->anim_start_ms;
        if (el < SW_ANIM_DUR_MS) {
            float t = (float)el / (float)SW_ANIM_DUR_MS;
            float inv = 1.0f - t;
            shift = (int)((1.0f - inv * inv * inv) * (float)CLASSIC_LCD_W);
            if (shift > 0 && shift < CLASSIC_LCD_W) {
                sliding = true;
                anim_more = true;
            }
        } else {
            app->anim_dir = 0;
        }
    }
    int split = CLASSIC_LCD_W - shift;
    for (int y = 0; y < CLASSIC_LCD_H; y++) {
        uint32_t *dst = app->fb + (size_t)(CLASSIC_LCD_Y + y) * app->layout.panel_w +
                        CLASSIC_LCD_X;
        const uint32_t *cur = app->lcd_buf + (size_t)y * CLASSIC_LCD_W;
        if (sliding && y >= CLASSIC_BAR_H) {
            const uint32_t *old = app->anim_prev_lcd + (size_t)y * CLASSIC_LCD_W;
            if (app->anim_dir > 0) {
                memcpy(dst, old + shift, (size_t)split * 4u);
                memcpy(dst + split, cur, (size_t)shift * 4u);
            } else {
                memcpy(dst, cur + split, (size_t)shift * 4u);
                memcpy(dst + shift, old, (size_t)split * 4u);
            }
        } else {
            memcpy(dst, cur, (size_t)CLASSIC_LCD_W * 4u);
        }
    }
    app->wheel_dirty = false;
    return anim_more;
}
