/* visualizer/view_tape.c - landscape cassette deck.
 *
 * The cassette is an 800x480 scene, then rotated 90 degrees clockwise into the
 * 480x800 panel.  The user turns the device sideways; the frame itself covers
 * the whole screen and no LVGL widget is rotated (all text is baked into the
 * landscape canvas).  This is why the deck's labels are drawn with
 * vis_text_* rather than being ordinary widgets.
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define LAND_W 800
#define LAND_H 480

#define SHELL_X 24
#define SHELL_Y 36
#define SHELL_W 752
#define SHELL_H 316
#define PAPER_X 48
#define PAPER_Y 54
#define PAPER_W 704
#define PAPER_H 118
#define WIN_X 112
#define WIN_Y 188
#define WIN_W 576
#define WIN_H 132
#define REEL_LX 250
#define REEL_RX 550
#define REEL_CY 254
#define REEL_FLANGE 64
#define REEL_HUB 26
#define PACK_MIN 32.0
#define PACK_MAX 58.0
#define TAPE_OFF 26

static void fmt_time(int seconds, char *out, size_t cap) {
    if (seconds < 0) seconds = 0;
    if (seconds >= 3600)
        snprintf(out, cap, "%d:%02d:%02d", seconds / 3600,
                 (seconds % 3600) / 60, seconds % 60);
    else
        snprintf(out, cap, "%d:%02d", seconds / 60, seconds % 60);
}

static double pack_radius(double progress) {
    if (progress < 0) progress = 0;
    if (progress > 1) progress = 1;
    double lo = PACK_MIN * PACK_MIN;
    double hi = PACK_MAX * PACK_MAX;
    return sqrt(lo + (hi - lo) * progress);
}

static void draw_reel(VisCanvas *c, int cx, int cy, double rpack, double angle) {
    uint32_t ribbon = vis_rgb(C_TAPE_RIBBON);
    uint32_t paper = vis_rgb(C_TAPE_PAPER);
    uint32_t shell = vis_rgb(C_TAPE_SHELL);

    vis_canvas_circle(c, cx, cy, REEL_FLANGE, 0x4a4d52);
    vis_canvas_circle(c, cx, cy, REEL_FLANGE - 3, 0x2a2c30);
    vis_canvas_fill_circle(c, cx, cy, (int)(rpack + 0.5), ribbon);
    vis_canvas_circle(c, cx, cy, (int)(rpack + 0.5), 0x8a6a4e);

    vis_canvas_fill_circle(c, cx, cy, REEL_HUB, paper);
    vis_canvas_circle(c, cx, cy, REEL_HUB, 0x8e8576);
    for (int k = 0; k < 3; k++) {
        double a = angle + k * 2.0 * M_PI / 3.0;
        int x0 = cx + (int)(cos(a) * 6.0);
        int y0 = cy + (int)(sin(a) * 6.0);
        int x1 = cx + (int)(cos(a) * (REEL_HUB - 2));
        int y1 = cy + (int)(sin(a) * (REEL_HUB - 2));
        vis_canvas_line_w(c, x0, y0, x1, y1, shell, 6);
    }
    vis_canvas_fill_circle(c, cx, cy, 4, shell);
    vis_canvas_circle(c, cx, cy, 4, 0x8e8576);
}

static void draw_tape_band(VisCanvas *c, double rl, double rr) {
    uint32_t ribbon = vis_rgb(C_TAPE_RIBBON);
    for (int side = -1; side <= 1; side += 2) {
        int y = REEL_CY + side * TAPE_OFF;
        int x0 = REEL_LX + (int)(sqrt(fmax(1.0, rl * rl - TAPE_OFF * TAPE_OFF)) + 0.5);
        int x1 = REEL_RX - (int)(sqrt(fmax(1.0, rr * rr - TAPE_OFF * TAPE_OFF)) + 0.5);
        if (x1 > x0) {
            vis_canvas_line_w(c, x0, y, x1, y, ribbon, 3);
            vis_canvas_line(c, x0, y - 1, x1, y - 1, 0x8a6a4e);
        }
    }
}

static void draw_level_bar(VisCanvas *c, int x, int y, int w, int h,
                           float db, float peak_db, uint32_t base) {
    vis_canvas_fill_rect(c, x, y, w, h, 0x0d0e10);
    vis_canvas_rect(c, x, y, w, h, 0x2a2c30);
    int fill = (int)(vis_db_frac(db) * w);
    if (fill > 0) {
        uint32_t col = vis_color_lerp(base, vis_rgb(C_WARN),
                                      vis_db_frac(db) * 0.7);
        vis_canvas_fill_rect(c, x + 1, y + 1, fill, h - 2, col);
    }
    if (peak_db > -59.0f) {
        int px = x + (int)(vis_db_frac(peak_db) * w);
        if (px < x + 2) px = x + 2;
        if (px > x + w - 2) px = x + w - 2;
        vis_canvas_fill_rect(c, px, y + 1, 2, h - 2, vis_rgb(C_STRONG));
    }
}

void vis_tape_build(Visualizer *v) {
    ui_set_hidden(v->lbl_mode, 1);
    ui_set_hidden(v->lbl_stat, 1);
    ui_set_hidden(v->lbl_title, 1);
    ui_set_hidden(v->lbl_artist, 1);
    ui_set_hidden(v->lbl_elapsed, 1);
    ui_set_hidden(v->lbl_duration, 1);
    ui_set_hidden(v->lbl_hint, 1);
    ui_set_hidden(v->bar_bg, 1);
    ui_set_hidden(v->bar_fill, 1);

    if (vis_canvas_init(&v->tape.land, v->full, 0, 0, LAND_W, LAND_H) == 0)
        ui_set_hidden(v->tape.land.obj, 1);
    v->tape.progress = -1.0;
    v->tape.hint_until = lv_tick_get() + 1800;
    for (int i = 0; i < 2; i++) {
        v->tape.angle[i] = 0.0;
        v->tape.level_db[i] = -60.0f;
        v->tape.peak_hold_db[i] = -60.0f;
    }
}

void vis_tape_draw(Visualizer *v, const int16_t *pcm, int frames,
                   int channels, int rate, double dt) {
    if (!v || !v->full_open) return;
    VisCanvas *c = &v->tape.land;
    if (!c->obj || !c->data) return;
    const UiFonts *fonts = v->fonts;

    VisLevels lv;
    vis_pcm_levels(pcm, frames, channels, &lv);
    for (int ch = 0; ch < 2; ch++) {
        double target = v->info.playing ? vis_lin_to_db(lv.rms[ch]) : -60.0;
        if (target > v->tape.level_db[ch])
            v->tape.level_db[ch] += (float)((target - v->tape.level_db[ch]) * 0.5);
        else {
            v->tape.level_db[ch] -= 1.2f;
            if (v->tape.level_db[ch] < -60.0f) v->tape.level_db[ch] = -60.0f;
        }
        double tp = v->info.playing ? vis_lin_to_db(lv.peak[ch]) : -60.0;
        if (tp > v->tape.peak_hold_db[ch]) v->tape.peak_hold_db[ch] = (float)tp;
        else {
            v->tape.peak_hold_db[ch] -= 0.7f;
            if (v->tape.peak_hold_db[ch] < -60.0f)
                v->tape.peak_hold_db[ch] = -60.0f;
        }
    }

    int elapsed = v->info.elapsed;
    if (v->info.playing && v->info.duration > 0 && !v->demo) {
        uint32_t age = lv_tick_get() - v->info_ms;
        if (age > 0 && age < 1200) elapsed += (int)(age / 1000);
    }
    if (elapsed < 0) elapsed = 0;
    if (v->info.duration > 0 && elapsed > v->info.duration)
        elapsed = v->info.duration;

    double target = 0.0;
    if (v->info.duration > 0) target = (double)elapsed / v->info.duration;
    if (v->tape.progress < 0.0 || dt <= 0.0)
        v->tape.progress = target;
    else
        v->tape.progress += (target - v->tape.progress) * fmin(1.0, dt * 4.0);
    if (v->tape.progress < 0) v->tape.progress = 0;
    if (v->tape.progress > 1) v->tape.progress = 1;

    double rl = pack_radius(1.0 - v->tape.progress);
    double rr = pack_radius(v->tape.progress);
    if (v->info.playing && frames > 0) {
        v->tape.angle[0] += dt * 2.4 * (40.0 / rl);
        v->tape.angle[1] += dt * 2.4 * (40.0 / rr);
        v->tape.angle[0] = fmod(v->tape.angle[0], 2.0 * M_PI);
        v->tape.angle[1] = fmod(v->tape.angle[1], 2.0 * M_PI);
    }

    vis_canvas_fill_vgradient(c, 0, 0, LAND_W, LAND_H, C_ELEV_RGB, C_BG_RGB);

    /* shell */
    vis_canvas_fill_round_rect(c, SHELL_X, SHELL_Y, SHELL_W, SHELL_H, 18,
                               0x3a3d42);
    vis_canvas_fill_round_rect(c, SHELL_X + 2, SHELL_Y + 2, SHELL_W - 4,
                               SHELL_H - 4, 16, vis_rgb(C_TAPE_SHELL));

    int screws[4][2] = {{40, 46}, {760, 46}, {40, 342}, {760, 342}};
    for (int i = 0; i < 4; i++) {
        vis_canvas_fill_circle(c, screws[i][0], screws[i][1], 4, 0x0f1012);
        vis_canvas_circle(c, screws[i][0], screws[i][1], 4, 0x5a5d62);
    }

    /* label paper */
    vis_canvas_fill_round_rect(c, PAPER_X - 2, PAPER_Y - 2, PAPER_W + 4,
                               PAPER_H + 4, 5, 0x8f8778);
    vis_canvas_fill_round_rect(c, PAPER_X, PAPER_Y, PAPER_W, PAPER_H, 4,
                               vis_rgb(C_TAPE_PAPER));
    vis_canvas_hline(c, PAPER_X + 16, PAPER_X + PAPER_W - 16, 150, 0xb9b09e);

    /* window and reels */
    vis_canvas_fill_round_rect(c, WIN_X - 2, WIN_Y - 2, WIN_W + 4, WIN_H + 4,
                               9, 0x3a3d42);
    vis_canvas_fill_round_rect(c, WIN_X, WIN_Y, WIN_W, WIN_H, 8, 0x090a0b);
    draw_tape_band(c, rl, rr);
    draw_reel(c, REEL_LX, REEL_CY, rl, v->tape.angle[0]);
    draw_reel(c, REEL_RX, REEL_CY, rr, v->tape.angle[1]);

    /* deck strip and meters */
    vis_canvas_fill_round_rect(c, 24, 366, 752, 56, 8, 0x111214);
    vis_canvas_round_rect(c, 24, 366, 752, 56, 8, 0x282a2e);
    draw_level_bar(c, 150, 376, 260, 10, v->tape.level_db[0],
                   v->tape.peak_hold_db[0], vis_rgb(C_ACCENT));
    draw_level_bar(c, 150, 398, 260, 10, v->tape.level_db[1],
                   v->tape.peak_hold_db[1], vis_rgb(C_SCOPE_R));

    /* counter progress */
    vis_canvas_hline(c, 24, 776, 424, 0x2a2c30);
    int pw = (int)(v->tape.progress * 752);
    if (pw > 0) vis_canvas_hline(c, 24, 24 + pw, 424, vis_rgb(C_ACCENT));

    /* all text is baked into this landscape frame */
    VisText text;
    vis_text_begin(c, &text);
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), 24, 4, 220,
                  TR(STR_VIS_MODE_TAPE), LV_TEXT_ALIGN_LEFT);
    char stat[64];
    if (rate % 1000 == 0)
        snprintf(stat, sizeof(stat), "%s · %d kHz",
                 v->info.playing ? "LIVE" : "PAUSE", rate / 1000);
    else
        snprintf(stat, sizeof(stat), "%s · %.1f kHz",
                 v->info.playing ? "LIVE" : "PAUSE", rate / 1000.0);
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), 540, 4, 236, stat,
                  LV_TEXT_ALIGN_RIGHT);

    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_TAPE_INK), PAPER_X + 16,
                  PAPER_Y + 8, 260, "SIDE A", LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_lg, vis_rgb(C_TAPE_INK), PAPER_X + 16,
                  PAPER_Y + 28, 600,
                  v->info.title[0] ? v->info.title : TR(STR_VIS_NOT_PLAYING),
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_sm, vis_rgb(C_TAPE_INK), PAPER_X + 16,
                  PAPER_Y + 62, 600,
                  v->info.artist[0] ? v->info.artist : "—",
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xl, vis_rgb(C_TAPE_INK), PAPER_X + PAPER_W - 70,
                  PAPER_Y + 14, 54, "A", LV_TEXT_ALIGN_CENTER);

    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), SHELL_X + 24,
                  SHELL_Y + SHELL_H - 30, 180, "STEREO CASSETTE",
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), 560,
                  SHELL_Y + SHELL_H - 30, 100, "TYPE II", LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), 680,
                  SHELL_Y + SHELL_H - 30, 70, "NR ON", LV_TEXT_ALIGN_RIGHT);

    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_ACCENT), 118, 370, 24,
                  "L", LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_SCOPE_R), 118, 392, 24,
                  "R", LV_TEXT_ALIGN_LEFT);

    char counter[24], sub[96], dur[24];
    fmt_time(elapsed, counter, sizeof(counter));
    fmt_time(v->info.duration, dur, sizeof(dur));
    vis_text_draw(&text, fonts->text_xl, vis_rgb(C_STRONG), 24, 428, 110,
                  counter, LV_TEXT_ALIGN_LEFT);
    if (v->info.duration > 0)
        snprintf(sub, sizeof(sub), "SIDE A · %s · %s",
                 v->info.playing ? TR(STR_VIS_TAPE_PLAYING) : TR(STR_VIS_TAPE_PAUSED), dur);
    else
        snprintf(sub, sizeof(sub), "SIDE A · %s",
                 v->info.playing ? TR(STR_VIS_TAPE_PLAYING) : TR(STR_VIS_TAPE_PAUSED));
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), 140, 450, 300, sub,
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xs, vis_rgb(C_DIM), 520, 450, 256,
                  TR(STR_VIS_EXIT_SHORT), LV_TEXT_ALIGN_RIGHT);

    if (!v->demo && (int32_t)(v->tape.hint_until - lv_tick_get()) > 0) {
        vis_canvas_fill_round_rect(c, 300, 2, 200, 24, 6,
                                   vis_rgb(C_ELEV));
        vis_text_draw(&text, fonts->text_xs, vis_rgb(C_TEXT), 300, 4, 200,
                      TR(STR_VIS_EXIT_HINT), LV_TEXT_ALIGN_CENTER);
    }
    vis_text_end(&text);

    /* The cassette scene is 800 px wide in landscape, i.e. 800 px tall after
     * the clockwise rotation.  WM1A's portrait panel is 854 tall, so centre
     * the rotated image instead of letting the rotate helper reject it. */
    vis_canvas_clear(&v->canvas, C_BG_RGB);
    vis_canvas_rotate_90_at(c, &v->canvas, 0, (UI_SCREEN_H - LAND_W) / 2);
    vis_canvas_flush(&v->canvas);
}
