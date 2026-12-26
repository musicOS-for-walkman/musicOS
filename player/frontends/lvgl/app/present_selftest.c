/* present_selftest.c - production-path BGRA/frame readback test.
 *
 * Runs the same upload + draw code as the player, renders into an FBO and
 * compares the pixels with a CPU reference.  It is meant to be run over adb
 * without looking at the screen:
 *
 *   musicos-player --present-selftest
 *   musicos-player --present-selftest=direct
 *   musicos-player --present-selftest=shader
 *
 * The test covers full-screen uploads, partial uploads, and the pitch path
 * used for LVGL dirty rectangles that are not full-width.  It prints PASS/FAIL
 * and exits nonzero on failure.
 */
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The production sampler is GL_LINEAR.  Even at 1:1, Mali's rasterizer can
 * land a fraction off a texel center, producing ±1-4 channel differences at
 * edges.  A real channel swap / flip / wrong pitch is 255 or large, so allow
 * a small filtering tolerance while failing on structural errors. */
#define PIXEL_TOL 8

static void pattern_rgba(int x, int y, int w, int h, uint8_t c[4]) {
    int bw = (w >= 128) ? 16 : 8;
    if (x >= w / 2 - bw / 2 && x < w / 2 + (bw + 1) / 2 &&
        y >= h / 2 - bw / 2 && y < h / 2 + (bw + 1) / 2) {
        c[0] = 255; c[1] = 255; c[2] = 0; c[3] = 128; /* yellow, half alpha */
        return;
    }
    if (x < w / 2 && y < h / 2) {
        c[0] = 255; c[1] = 0; c[2] = 0; c[3] = 255;   /* red */
    } else if (x >= w / 2 && y < h / 2) {
        c[0] = 0; c[1] = 255; c[2] = 0; c[3] = 255;   /* green */
    } else if (x < w / 2 && y >= h / 2) {
        c[0] = 0; c[1] = 0; c[2] = 255; c[3] = 255;   /* blue */
    } else {
        c[0] = 255; c[1] = 255; c[2] = 255; c[3] = 255; /* white */
    }
}

static void fill_bgra_topdown(uint8_t *buf, int w, int h, int pitch) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t c[4];
            pattern_rgba(x, y, w, h, c);
            uint8_t *q = buf + (size_t)y * pitch + (size_t)x * 4;
            q[0] = c[2]; q[1] = c[1]; q[2] = c[0]; q[3] = c[3];
        }
    }
}

/* out is GL order: row 0 is the bottom of the screen. */
static int check_readback(const char *label, const uint8_t *out,
                          int full, int ox, int oy, int sw, int sh,
                          int verbose) {
    int mismatch = 0, bad = 0, maxdiff = 0;
    int first_x = -1, first_y = -1;
    uint8_t first_exp[4] = {0}, first_got[4] = {0};

    for (int ry = 0; ry < UI_SCREEN_H; ry++) {
        int y = UI_SCREEN_H - 1 - ry;
        for (int x = 0; x < UI_SCREEN_W; x++) {
            uint8_t exp[4];
            if (!full && (x < ox || x >= ox + sw || y < oy || y >= oy + sh)) {
                exp[0] = exp[1] = exp[2] = exp[3] = 0; /* untouched black */
            } else {
                int px = full ? x : x - ox;
                int py = full ? y : y - oy;
                pattern_rgba(px, py, full ? UI_SCREEN_W : sw, full ? UI_SCREEN_H : sh, exp);
            }
            const uint8_t *got = out + ((size_t)ry * UI_SCREEN_W + x) * 4;
            int diff = 0;
            for (int i = 0; i < 4; i++) {
                int d = (int)exp[i] - (int)got[i];
                if (d < 0) d = -d;
                if (d > diff) diff = d;
            }
            if (diff) {
                mismatch++;
                if (diff > maxdiff) maxdiff = diff;
                if (diff > PIXEL_TOL) {
                    bad++;
                    if (first_x < 0) {
                        first_x = x; first_y = y;
                        memcpy(first_exp, exp, 4);
                        memcpy(first_got, got, 4);
                    }
                }
            }
        }
    }

    int pass = bad == 0;
    printf("[selftest] %s maxdiff=%d mismatch=%d bad=%d %s\n",
           label, maxdiff, mismatch, bad, pass ? "PASS" : "FAIL");
    if (!pass && verbose) {
        printf("[selftest]   first bad screen (%d,%d): expected "
               "(%u,%u,%u,%u) got (%u,%u,%u,%u)\n",
               first_x, first_y,
               first_exp[0], first_exp[1], first_exp[2], first_exp[3],
               first_got[0], first_got[1], first_got[2], first_got[3]);
    }
    return pass ? 0 : -1;
}

static int run_full(int mode, int verbose) {
    uint8_t *src = (uint8_t *)malloc((size_t)UI_SCREEN_W * UI_SCREEN_H * 4);
    uint8_t *out = (uint8_t *)malloc((size_t)UI_SCREEN_W * UI_SCREEN_H * 4);
    if (!src || !out) { free(src); free(out); return -1; }
    fill_bgra_topdown(src, UI_SCREEN_W, UI_SCREEN_H, UI_SCREEN_W * 4);

    present_set_bgra_mode(mode);
    present_reset_texture();
    present_upload_rect_bgra(src, 0, 0, UI_SCREEN_W, UI_SCREEN_H);
    double swz = present_t_swz, tex = present_t_tex;

    int rc;
    if (present_readback_rgba(out, UI_SCREEN_W, UI_SCREEN_H) != 0) {
        printf("[selftest] mode=%s full FAIL readback unavailable\n",
               present_bgra_mode_name(mode));
        rc = -1;
    } else {
        char label[64];
        snprintf(label, sizeof(label), "mode=%s full swz=%.2fms tex=%.2fms",
                 present_bgra_mode_name(mode), swz, tex);
        rc = check_readback(label, out, 1, 0, 0, UI_SCREEN_W, UI_SCREEN_H, verbose);
    }
    free(src);
    free(out);
    return rc;
}

static int run_partial(int mode, int use_pitch, int verbose) {
    const int pw = 64, ph = 64, ox = 100, oy = 200;
    const int pitch = use_pitch ? 80 * 4 : pw * 4;
    uint8_t *src = (uint8_t *)malloc((size_t)pitch * ph);
    uint8_t *out = (uint8_t *)malloc((size_t)UI_SCREEN_W * UI_SCREEN_H * 4);
    if (!src || !out) { free(src); free(out); return -1; }
    memset(src, 0xAA, (size_t)pitch * ph); /* poison row padding */
    fill_bgra_topdown(src, pw, ph, pitch);

    present_set_bgra_mode(mode);
    present_reset_texture();
    if (use_pitch)
        present_upload_rect_bgra_pitch(src, pitch, ox, oy, pw, ph);
    else
        present_upload_rect_bgra(src, ox, oy, pw, ph);
    double swz = present_t_swz, tex = present_t_tex;

    int rc;
    if (present_readback_rgba(out, UI_SCREEN_W, UI_SCREEN_H) != 0) {
        printf("[selftest] mode=%s partial-%s FAIL readback unavailable\n",
               present_bgra_mode_name(mode), use_pitch ? "pitch" : "contig");
        rc = -1;
    } else {
        char label[96];
        snprintf(label, sizeof(label),
                 "mode=%s partial-%s swz=%.2fms tex=%.2fms",
                 present_bgra_mode_name(mode), use_pitch ? "pitch" : "contig",
                 swz, tex);
        rc = check_readback(label, out, 0, ox, oy, pw, ph, verbose);
    }
    free(src);
    free(out);
    return rc;
}

int present_selftest(int mode, int verbose) {
    if (present_init(UI_SCREEN_W, UI_SCREEN_H) != 0) {
        printf("[selftest] RESULT=FAIL present_init\n");
        return 2;
    }

    int modes[3];
    int n = 0;
    if (mode == PRESENT_BGRA_CPU || mode == PRESENT_BGRA_DIRECT ||
        mode == PRESENT_BGRA_SHADER) {
        modes[n++] = mode;
    } else {
        modes[n++] = PRESENT_BGRA_CPU;
        modes[n++] = PRESENT_BGRA_DIRECT;
        modes[n++] = PRESENT_BGRA_SHADER;
    }

    int passed = 0;
    for (int i = 0; i < n; i++) {
        printf("[selftest] begin mode=%s\n",
               present_bgra_mode_name(modes[i]));
        int a = run_full(modes[i], verbose);
        int b = run_partial(modes[i], 0, verbose);
        int c = run_partial(modes[i], 1, verbose);
        int ok = (a == 0 && b == 0 && c == 0);
        if (ok) passed++;
        printf("[selftest] mode=%s %s\n",
               present_bgra_mode_name(modes[i]), ok ? "PASS" : "FAIL");
    }

    present_close();
    int ok = passed == n;
    printf("[selftest] RESULT=%s (%d/%d modes)\n", ok ? "PASS" : "FAIL",
           passed, n);
    return ok ? 0 : 1;
}
