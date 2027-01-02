/* theme_test.c - accent presets and theme.conf (make theme-test). */
#include "frontends/lvgl/ui/ui_theme.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;
#define CHECK(c) do { if (!(c)) { g_fail++; \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* The palette is all this test links; LVGL itself is not needed. */
lv_color_t lv_color_hex(uint32_t c) {
    lv_color_t out;
    out.red = (uint8_t)(c >> 16);
    out.green = (uint8_t)(c >> 8);
    out.blue = (uint8_t)c;
    return out;
}

static double lum(uint32_t c) {
    double v[3];
    for (int i = 0; i < 3; i++) {
        double x = ((c >> (16 - 8 * i)) & 0xff) / 255.0;
        v[i] = x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

static double contrast(uint32_t a, uint32_t b) {
    double x = lum(a), y = lum(b);
    return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05);
}

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

int main(void) {
    /* The default is the original palette. */
    CHECK(ui_theme_accent() == UI_ACCENT_AMBER);
    CHECK(C_ACCENT_RGB == 0xd9ac78 && C_ACCENT_ROW_RGB == 0xc8a46a);
    CHECK(C_ACCENT_HI_RGB == 0xe6c59b && C_ACCENT_EDGE_RGB == 0x5a4a33);

    for (int m = 0; m < 2; m++) {
        ui_theme_set_mode((UiThemeMode)m);
        ui_theme_set_accent(UI_ACCENT_AMBER);
        uint32_t base[UI_C_COUNT];
        for (int c = 0; c < UI_C_COUNT; c++) base[c] = ui_theme_rgb((UiColorId)c);
        CHECK(ui_theme_accent_rgb(UI_ACCENT_AMBER) == base[UI_C_ACCENT]);
        for (int a = 0; a < UI_ACCENT_COUNT; a++) {
            ui_theme_set_accent((UiAccent)a);
            CHECK(C_ACCENT_RGB == ui_theme_accent_rgb((UiAccent)a));
            CHECK(contrast(C_ACCENT_RGB, C_BG_RGB) >= 4.5);
            CHECK(contrast(C_ACCENT_HI_RGB, C_BG_RGB) >= 3.0);
            CHECK(contrast(C_ON_ACCENT_RGB, C_ACCENT_RGB) >= 4.5);
            CHECK(C_ACCENT_RGB != C_SCOPE_R_RGB);
            /* Nothing but the accent roles and the right trace may move. */
            for (int c = 0; c < UI_C_COUNT; c++)
                if (c != UI_C_ACCENT && c != UI_C_ACCENT_ROW &&
                    c != UI_C_ACCENT_HI && c != UI_C_ACCENT_EDGE &&
                    c != UI_C_SCOPE_R && c != UI_C_ON_ACCENT)
                    CHECK(ui_theme_rgb((UiColorId)c) == base[c]);
        }
    }

    /* Any custom colour ends up readable, and a readable one is not touched. */
    ui_theme_set_accent(UI_ACCENT_CUSTOM);
    for (int m = 0; m < 2; m++) {
        ui_theme_set_mode((UiThemeMode)m);
        for (uint32_t i = 0; i < 9 * 9 * 9; i++) {
            uint32_t r = i % 9 * 255 / 8, g = i / 9 % 9 * 255 / 8,
                     b = i / 81 * 255 / 8, rgb = r << 16 | g << 8 | b;
            ui_theme_set_custom(rgb);
            CHECK(ui_theme_custom() == rgb);
            CHECK(C_ACCENT_RGB == ui_theme_readable(rgb));
            CHECK(contrast(C_ACCENT_RGB, C_BG_RGB) >= 4.49);
            CHECK(C_ACCENT_RGB != C_SCOPE_R_RGB);
            CHECK(contrast(C_ON_ACCENT_RGB, C_ACCENT_RGB) >= 4.5);
            if (contrast(rgb, C_BG_RGB) >= 4.51) CHECK(C_ACCENT_RGB == rgb);
        }
    }

    /* Lightening a dark violet leaves it violet, not grey. */
    ui_theme_set_mode(UI_THEME_DARK);
    uint32_t v = ui_theme_readable(0x301060);
    CHECK((v & 0xff) == 0xff && (v & 0xff) - (v >> 8 & 0xff) > 0x60);

    char path[] = "/tmp/theme-test.XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd >= 0) close(fd);
    for (int m = 0; m < 2; m++)
        for (int a = 0; a < UI_ACCENT_COUNT; a++) {
            ui_theme_set_mode((UiThemeMode)m);
            ui_theme_set_accent((UiAccent)a);
            ui_theme_set_custom(0x0a8f3cu);
            CHECK(ui_theme_save(path) == 0);
            ui_theme_set_custom(0xffffff);
            ui_theme_set_mode(m ? UI_THEME_DARK : UI_THEME_LIGHT);
            ui_theme_set_accent((UiAccent)((a + 1) % UI_ACCENT_COUNT));
            CHECK(ui_theme_load(path) == 0);
            CHECK(ui_theme_mode() == (UiThemeMode)m);
            CHECK(ui_theme_accent() == (UiAccent)a);
            CHECK(ui_theme_custom() == 0x0a8f3cu);
        }

    /* A file from before accents, unknown names, junk, no file. */
    ui_theme_set_mode(UI_THEME_DARK);
    ui_theme_set_accent(UI_ACCENT_AMBER);
    put(path, "theme=light\n");
    CHECK(ui_theme_load(path) == 0);
    CHECK(ui_theme_mode() == UI_THEME_LIGHT);
    CHECK(ui_theme_accent() == UI_ACCENT_AMBER);
    put(path, "theme=dark\naccent=plaid\n");
    CHECK(ui_theme_load(path) == 0);
    CHECK(ui_theme_mode() == UI_THEME_DARK);
    CHECK(ui_theme_accent() == UI_ACCENT_AMBER);
    ui_theme_set_custom(0x123456);
    put(path, "custom=12345\n");
    CHECK(ui_theme_load(path) == -1);
    put(path, "custom=0x1234\n");
    CHECK(ui_theme_load(path) == -1);
    put(path, "custom=\n");
    CHECK(ui_theme_load(path) == -1);
    CHECK(ui_theme_custom() == 0x123456);
    put(path, "junk\n");
    CHECK(ui_theme_load(path) == -1);
    unlink(path);
    CHECK(ui_theme_load(path) == -1);
    ui_theme_set_accent((UiAccent)99);
    CHECK(ui_theme_accent() == UI_ACCENT_AMBER);

    printf("theme-test: %s\n", g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}
