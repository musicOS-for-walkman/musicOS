/* bootui.c - minimal GRUB-like boot menu + log console for musicOS initramfs */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <stdarg.h>

#include "musicos_platform/present.h"
#include "ums.h"
#include "font8x16.h"
#include "../panel_geometry.h"

#define W PANEL_W
#define H PANEL_H

#if MUSICOS_PANEL_H == 854
#define PANEL_MODEL "NW-WM1A / MT8590"
#else
#define PANEL_MODEL "NW-ZX300A / MT8590"
#endif
#define NITEMS 6
#define LOG_MAX 48
#define LOG_LINE 128

static uint32_t fb[W * H];

/* /contents is unmounted while a LUN exposes p29, so the log falls back to the
 * tmpfs copy; ums_start()/ums_stop() record the reason in /tmp/ums.log. */
static void blog(const char *fmt, ...) {
    FILE *f = fopen("/contents/musicOS/bootui.log", "a");
    if (!f) f = fopen("/tmp/bootui.log", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}
static const char *items[NITEMS] = {
    "musicOS Slot-A",
    "musicOS Slot-B",
    "Sony Walkman",
    "Boot log",
    "UMS mode",
    "Shutdown"
};

enum { MODE_MENU = 0, MODE_LOG = 1, MODE_UMS = 2 };

static char log_lines[LOG_MAX][LOG_LINE];
static int log_count = 0;
static int mode = MODE_MENU;
static int sel = 0;
static int def = 0;
static int avail[NITEMS];
static int deadline_ms = 0;
static uint64_t deadline = 0;
static int fds[16], nfds = 0;
static int tx = -1, ty = -1;
/* Native touch range, read from evdev; WM1A is 959x1707, ZX300A 959x1599. */
static int abs_x_max = 959, abs_y_max = 1599;
static int chosen = 0;
static char bootmsg[64];

static void ums_enter(void);

static uint32_t RGBA(int r, int g, int b) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | (255u << 24);
}
#define C_BG     RGBA(10, 12, 20)
#define C_FG     RGBA(225, 230, 240)
#define C_DIM    RGBA(130, 140, 160)
#define C_ACC    RGBA(90, 200, 255)
#define C_SEL    RGBA(30, 70, 120)
#define C_GREEN  RGBA(120, 230, 160)
#define C_WARN   RGBA(255, 190, 80)
#define C_RED    RGBA(255, 100, 100)

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void fill(uint32_t c) {
    for (int i = 0; i < W * H; i++) fb[i] = c;
}

static void rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; yy++) {
        uint32_t *p = fb + yy * W + x;
        for (int xx = 0; xx < w; xx++) p[xx] = c;
    }
}

static void draw_char(int x, int y, unsigned char ch, uint32_t c, int scale) {
    if (ch < 32 || ch > 126 || scale < 1) return;
    const unsigned char *g = font8x16[ch - 32];
    for (int row = 0; row < 16; row++) {
        unsigned char bits = g[row];
        for (int col = 0; col < 8; col++) {
            if (!(bits & (0x80u >> col))) continue;
            int px = x + col * scale, py = y + row * scale;
            if (px < 0 || py < 0 || px + scale > W || py + scale > H) continue;
            for (int dy = 0; dy < scale; dy++) {
                uint32_t *p = fb + (py + dy) * W + px;
                for (int dx = 0; dx < scale; dx++) p[dx] = c;
            }
        }
    }
}

static void draw_text(int x, int y, const char *s, uint32_t c, int scale) {
    if (!s) return;
    int cx = x;
    for (; *s; s++) {
        if (*s == '\n') { y += 16 * scale; cx = x; continue; }
        draw_char(cx, y, (unsigned char)*s, c, scale);
        cx += 8 * scale;
        if (cx >= W) return;
    }
}

static void draw_text_right(int right, int y, const char *s, uint32_t c, int scale) {
    int w = (int)strlen(s) * 8 * scale;
    draw_text(right - w, y, s, c, scale);
}

static int read_file(const char *path, char *buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    for (int i = 0; i < n; i++) {
        if (buf[i] == '\r' || buf[i] == '\n') buf[i] = 0;
    }
    return 0;
}

static int file_ok(const char *path) {
    return access(path, R_OK) == 0;
}

static void update_avail(void) {
    /* ADR-0095: slots live on p27 (/opt3/musicOS); /contents stays as the
     * migration fallback for images installed before the move. */
    avail[0] = file_ok("/opt3/musicOS/rootfs-a.ext4") ||
               file_ok("/contents/musicOS/rootfs-a.ext4");
    avail[1] = file_ok("/opt3/musicOS/rootfs-b.ext4") ||
               file_ok("/contents/musicOS/rootfs-b.ext4");
    avail[2] = 1;
    avail[3] = 1;
    avail[4] = 1;
    avail[5] = 1;
}

static int slot_index(const char *s) {
    if (!s) return -1;
    if (strstr(s, "sony")) return 2;
    if (strstr(s, "slot-b") || !strcmp(s, "b") || !strcmp(s, "1")) return 1;
    if (strstr(s, "slot-a") || !strcmp(s, "a") || !strcmp(s, "0") ||
        strstr(s, "musicos")) return 0;
    return -1;
}

/* Default focus: persisted boot.default, then a one-shot selector, then the
 * first available image, then Sony. No HOLD involvement. */
static int read_default(void) {
    char b[32];
    int idx = -1;
    update_avail();
    if (read_file("/contents/musicOS/boot.default", b, sizeof b) == 0) {
        idx = slot_index(b);
        blog("boot.default=%s -> %d", b, idx);
    }
    if (idx < 0 && read_file("/contents/musicOS/boot.once", b, sizeof b) == 0) {
        idx = slot_index(b);
        blog("boot.once=%s -> %d", b, idx);
    }
    if (idx < 0 && read_file("/contents/musicOS/boot.slot", b, sizeof b) == 0) {
        idx = slot_index(b);
        blog("boot.slot=%s -> %d", b, idx);
    }
    if (idx == 0 && !avail[0]) idx = avail[1] ? 1 : 2;
    if (idx == 1 && !avail[1]) idx = avail[0] ? 0 : 2;
    if (idx < 0) idx = avail[0] ? 0 : (avail[1] ? 1 : 2);
    return idx;
}

static void write_default(int idx) {
    const char *v = idx == 0 ? "a" : idx == 1 ? "b" : "sony";
    int fd = open("/contents/musicOS/boot.default",
                  O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, v, strlen(v));
        write(fd, "\n", 1);
        close(fd);
        blog("boot.default=%s", v);
    } else {
        blog("write boot.default failed: %d", errno);
    }
}

static void append_log_file(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    char buf[8192];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    char *p = buf;
    while (*p && log_count < LOG_MAX) {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        int len = (int)strlen(p);
        if (len > LOG_LINE - 1) len = LOG_LINE - 1;
        memcpy(log_lines[log_count], p, len);
        log_lines[log_count][len] = 0;
        log_count++;
        if (!e) break;
        p = e + 1;
    }
}

static void load_log(void) {
    log_count = 0;
    /* Previous boots first, current init log last (most recent at bottom). */
    append_log_file("/contents/musicOS/boot.log");
    append_log_file("/tmp/boot.log");
    if (log_count == 0)
        snprintf(log_lines[log_count++], LOG_LINE, "no boot log");
}

static int hit_item(int x, int y) {
    const int mx = 24, my = 100, mw = 432, ih = 64;
    if (x < mx || x >= mx + mw) return -1;
    if (y < my || y >= my + ih * NITEMS) return -1;
    return (y - my) / ih;
}

static void draw_boot_screen(void) {
    fill(C_BG);
    rect(0, 0, W, 4, C_ACC);
    draw_text(24, 24, "musicOS boot menu", C_DIM, 2);
    draw_text(24, 64, PANEL_MODEL, C_DIM, 1);
    for (int i = 0; i < NITEMS; i++)
        draw_text(78, 100 + i * 64 + 12, items[i], C_DIM, 2);
    draw_text(24, H - 240, bootmsg, C_GREEN, 2);
    draw_text(24, H - 200, "please wait, handoff in progress", C_DIM, 1);
}

static void write_choice(const char *s) {
    int fd = open("/tmp/boot.choice", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, s, strlen(s));
        write(fd, "\n", 1);
        close(fd);
    }
}

static void finish_choice(void) {
    draw_boot_screen();
    /* all three Mali fbdev buffers must show the handoff screen */
    present_frame(fb);
    present_frame(fb);
    present_frame(fb);
    usleep(700000);
    _exit(0);
}

static void choose(int idx) {
    if (chosen) return;
    if (ums_active()) {
        blog("choose refused: UMS active");
        return;
    }
    if (idx == 3) {
        mode = MODE_LOG;
        deadline = 0;
        load_log();
        return;
    }
    if (idx == 4) {
        deadline = 0;
        ums_enter();
        return;
    }
    if (idx == 5) {
        chosen = 1;
        deadline = 0;
        snprintf(bootmsg, sizeof bootmsg, "Shutting down...");
        blog("choice shutdown");
        write_choice("shutdown");
        finish_choice();
    }
    if (idx < 2 && !avail[idx]) {
        snprintf(bootmsg, sizeof bootmsg, "%s image missing",
                 idx == 0 ? "Slot-A" : "Slot-B");
        blog("choice rejected: %s missing", idx == 0 ? "a" : "b");
        deadline = 0;
        return;
    }

    chosen = 1;
    deadline = 0;
    const char *choice = idx == 0 ? "a" : idx == 1 ? "b" : "sony";
    write_choice(choice);
    write_default(idx);
    snprintf(bootmsg, sizeof bootmsg, "Booting %s...", items[idx]);
    blog("booting %s", choice);
    finish_choice();
}

static void draw_menu(void) {
    fill(C_BG);
    rect(0, 0, W, 4, C_ACC);
    draw_text(24, 24, "musicOS boot menu", C_FG, 2);
    draw_text(24, 64, PANEL_MODEL, C_DIM, 1);

    char cnt[64];
    int remain = 0;
    if (deadline) {
        uint64_t n = now_ms();
        remain = n >= deadline ? 0 : (int)((deadline - n + 999) / 1000);
        if (remain < 0) remain = 0;
    }
    snprintf(cnt, sizeof cnt, "auto %s in %ds", items[def], remain);
    if (deadline) draw_text_right(W - 24, 64, cnt, C_WARN, 1);
    else draw_text_right(W - 24, 64, "manual", C_DIM, 1);

    for (int i = 0; i < NITEMS; i++) {
        int y = 100 + i * 64;
        int missing = i < 2 && !avail[i];
        if (i == sel) {
            rect(24, y, 432, 56, C_SEL);
            rect(24, y, 5, 56, C_ACC);
            draw_char(44, y + 20, '>', C_ACC, 2);
        }
        draw_text(78, y + 12, items[i],
                  missing ? C_RED : (i == sel ? C_FG : C_DIM), 2);
        if (missing) draw_text_right(W - 30, y + 20, "missing", C_RED, 1);
    }

    draw_text(24, 492, "boot log", C_ACC, 1);
    rect(24, 510, 432, 1, RGBA(50, 60, 80));
    int lines = 8;
    int first = log_count > lines ? log_count - lines : 0;
    for (int i = 0; i < lines && first + i < log_count; i++) {
        draw_text(24, 516 + i * 16, log_lines[first + i], C_GREEN, 1);
    }
    if (bootmsg[0])
        draw_text(24, H - 80, bootmsg, C_WARN, 1);
    draw_text(24, H - 24, "Vol +/-: select    Play: boot    Touch: tap", C_DIM, 1);
}

static void draw_log(void) {
    fill(C_BG);
    rect(0, 0, W, 4, C_ACC);
    draw_text(24, 24, "boot log", C_FG, 2);
    rect(24, 64, 432, 1, RGBA(50, 60, 80));
    int lines = (H - 112) / 16;
    int first = log_count > lines ? log_count - lines : 0;
    for (int i = 0; i < lines && first + i < log_count; i++)
        draw_text(16, 76 + i * 16, log_lines[first + i], C_GREEN, 1);
    draw_text(24, H - 24, "any key / tap: back", C_DIM, 1);
}

/* --- UMS mode submenu ---------------------------------------------------
 *
 * Idle: the checkboxes toggle (internal vs whole eMMC are exclusive) and the
 * bottom button attaches the LUNs.  Active: focus still moves so the user can
 * read the screen, but every toggle is refused and only "Stop UMS mode" acts;
 * Back stays disabled because leaving with a LUN attached would hand a live
 * block device to boot.sh / switch_root.
 */
enum {
    UMS_ROW_INTERNAL,
    UMS_ROW_EMMC,
    UMS_ROW_SD,
    UMS_ROW_ACTION,
    UMS_ROW_BACK,
    UMS_NROWS
};

static struct {
    int focus;
    int internal, emmc, sd;
    int has_internal, has_emmc, has_sd;
    int active;
    char status[96];
} ums_ui;

static int ums_row_y(int row) {
    static const int tops[UMS_NROWS] = {124, 180, 266, -176, -112};
    int y = tops[row];
    return y < 0 ? H + y : y;
}

static void ums_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ums_ui.status, sizeof ums_ui.status, fmt, ap);
    va_end(ap);
}

static void ums_enter(void) {
    mode = MODE_UMS;
    deadline = 0;
    if (ums_ui.focus < 0 || ums_ui.focus >= UMS_NROWS) ums_ui.focus = UMS_ROW_INTERNAL;
    ums_ui.active = ums_active();
    ums_probe(&ums_ui.has_internal, &ums_ui.has_emmc, &ums_ui.has_sd);
    ums_ui.status[0] = 0;
    blog("ums enter active=%d has=%d%d%d", ums_ui.active,
         ums_ui.has_internal, ums_ui.has_emmc, ums_ui.has_sd);
}

static void ums_leave(void) {
    mode = MODE_MENU;
    deadline = 0;
    update_avail();
    blog("ums leave");
}

static void ums_toggle(int row) {
    if (ums_ui.active) {
        ums_status("settings locked: press Stop UMS first");
        return;
    }
    if (row == UMS_ROW_INTERNAL) {
        if (!ums_ui.has_internal) { ums_status("internal storage not found"); return; }
        ums_ui.internal = !ums_ui.internal;
        if (ums_ui.internal) ums_ui.emmc = 0;
    } else if (row == UMS_ROW_EMMC) {
        if (!ums_ui.has_emmc) { ums_status("eMMC block device not found"); return; }
        ums_ui.emmc = !ums_ui.emmc;
        if (ums_ui.emmc) ums_ui.internal = 0;
    } else if (row == UMS_ROW_SD) {
        if (!ums_ui.has_sd) { ums_status("no SD card detected"); return; }
        ums_ui.sd = !ums_ui.sd;
    }
    ums_ui.status[0] = 0;
    blog("ums toggle row=%d => %d%d%d", row, ums_ui.internal, ums_ui.emmc, ums_ui.sd);
}

static void ums_action(void) {
    char err[96];
    if (ums_ui.active) {
        err[0] = 0;
        if (ums_stop(err, sizeof err) != 0) {
            ums_status("%s", err[0] ? err : "UMS stop failed");
            blog("ums stop failed: %s", err);
            return;
        }
        ums_ui.active = 0;
        ums_ui.status[0] = 0;
        update_avail();
        blog("ums stopped");
        return;
    }
    if (!ums_ui.internal && !ums_ui.emmc && !ums_ui.sd) {
        ums_status("select at least one LUN");
        return;
    }
    err[0] = 0;
    if (ums_start(ums_ui.internal, ums_ui.emmc, ums_ui.sd, err, sizeof err) != 0) {
        ums_status("%s", err[0] ? err : "UMS start failed");
        blog("ums start failed: %s", err);
        return;
    }
    ums_ui.active = 1;
    ums_ui.status[0] = 0;
    blog("ums started %d%d%d", ums_ui.internal, ums_ui.emmc, ums_ui.sd);
}

static void ums_activate(int row) {
    if (row == UMS_ROW_ACTION) {
        ums_action();
    } else if (row == UMS_ROW_BACK) {
        if (ums_ui.active) { ums_status("stop UMS before leaving"); return; }
        ums_leave();
    } else {
        ums_toggle(row);
    }
}

static void ums_key(int code) {
    deadline = 0;
    if (code == KEY_VOLUMEUP || code == KEY_UP) {
        ums_ui.focus = (ums_ui.focus + UMS_NROWS - 1) % UMS_NROWS;
    } else if (code == KEY_VOLUMEDOWN || code == KEY_DOWN) {
        ums_ui.focus = (ums_ui.focus + 1) % UMS_NROWS;
    } else if (code == KEY_ENTER || code == KEY_PLAYPAUSE || code == KEY_PLAY) {
        ums_activate(ums_ui.focus);
    } else if (code == KEY_BACK || code == KEY_ESC) {
        if (ums_ui.active) ums_status("stop UMS before leaving");
        else ums_leave();
    }
}

static int ums_hit(int x, int y) {
    if (x < 24 || x >= 456) return -1;
    for (int r = 0; r < UMS_NROWS; r++) {
        int top = ums_row_y(r);
        if (y >= top && y < top + 56) return r;
    }
    return -1;
}

static void ums_draw_check_row(int row, const char *label, const char *hint,
                               int checked, int available) {
    int y = ums_row_y(row);
    int focus = (ums_ui.focus == row);
    if (focus) {
        rect(24, y, 432, 56, C_SEL);
        rect(24, y, 5, 56, C_ACC);
        draw_char(44, y + 20, '>', C_ACC, 2);
    }
    uint32_t box_c = !available ? C_RED
                    : ums_ui.active ? C_DIM
                    : (checked ? C_GREEN : C_DIM);
    char box[8];
    snprintf(box, sizeof box, "[%c]", checked ? 'x' : ' ');
    draw_text(78, y + 16, box, box_c, 2);
    draw_text(134, y + 16, label, !available ? C_RED : (focus ? C_FG : C_DIM), 2);
    if (ums_ui.active) {
        draw_text_right(W - 24, y + 22, "locked", C_WARN, 1);
    } else if (!available) {
        draw_text_right(W - 24, y + 22, "missing", C_RED, 1);
    } else {
        draw_text(134 + (int)strlen(label) * 16 + 6, y + 22, hint, C_DIM, 1);
    }
}

static void ums_draw_button(int row, const char *label, int enabled) {
    int y = ums_row_y(row);
    int focus = (ums_ui.focus == row);
    if (focus) rect(24, y, 432, 56, C_SEL);
    uint32_t border = !enabled ? RGBA(60, 66, 84)
                     : (focus ? C_ACC : RGBA(80, 110, 150));
    rect(24, y, 432, 2, border);
    rect(24, y + 54, 432, 2, border);
    rect(24, y, 2, 56, border);
    rect(454, y, 2, 56, border);
    int tw = (int)strlen(label) * 16;
    draw_text((W - tw) / 2, y + 16, label, enabled ? C_FG : C_DIM, 2);
}

static void draw_ums(void) {
    fill(C_BG);
    rect(0, 0, W, 4, C_ACC);
    draw_text(24, 24, "UMS mode", C_FG, 2);
    draw_text(24, 64, PANEL_MODEL, C_DIM, 1);
    draw_text_right(W - 24, 64, "USB mass storage", C_DIM, 1);
    rect(24, 92, 432, 1, RGBA(50, 60, 80));

    draw_text(24, 104, "Internal storage", C_DIM, 1);
    draw_text(24, 246, "SD card", C_DIM, 1);

    ums_draw_check_row(UMS_ROW_INTERNAL, "Internal storage", "(p29)",
                       ums_ui.internal, ums_ui.has_internal);
    ums_draw_check_row(UMS_ROW_EMMC, "Whole eMMC", "(raw mmcblk0)",
                       ums_ui.emmc, ums_ui.has_emmc);
    ums_draw_check_row(UMS_ROW_SD, "SD card", "(mmcblk1)",
                       ums_ui.sd, ums_ui.has_sd);

    int ly = 330;
    const char *state;
    uint32_t sc;
    if (ums_ui.active) {
        state = "Active: host may read and write the LUNs";
        sc = C_GREEN;
    } else if (ums_ui.internal || ums_ui.emmc || ums_ui.sd) {
        state = "Selected: press Enable USB LUN";
        sc = C_FG;
    } else {
        state = "Idle: select at least one LUN";
        sc = C_DIM;
    }
    draw_text(24, ly, state, sc, 1);
    ly += 16;
    if (ums_ui.emmc) {
        draw_text(24, ly, "raw eMMC: any host write is permanent", C_RED, 1);
        ly += 16;
    }
    if (ums_ui.active) {
        const char *warn = ums_warning();
        if (warn) {
            draw_text(24, ly, warn, C_RED, 1);
            ly += 16;
        }
        draw_text(24, ly, "settings locked; press Stop UMS first", C_WARN, 1);
        ly += 16;
    }
    if (ums_ui.status[0]) draw_text(24, ly, ums_ui.status, C_WARN, 1);

    ums_draw_button(UMS_ROW_ACTION,
                    ums_ui.active ? "Stop UMS mode" : "Enable USB LUN", 1);
    ums_draw_button(UMS_ROW_BACK, "Back", !ums_ui.active);
    draw_text(24, H - 24,
              ums_ui.active ? "Vol +/-: move   Play: stop   Back: locked"
                            : "Vol +/-: move   Play: ok   Back: menu",
              C_DIM, 1);
}

static void on_key(int code, int down) {
    blog("key code=%d down=%d", code, down);
    if (!down) return;
    if (mode == MODE_LOG) {
        mode = MODE_MENU;
        deadline = 0;
        return;
    }
    if (mode == MODE_UMS) {
        ums_key(code);
        return;
    }
    if (mode != MODE_MENU) return;
    if (code == KEY_VOLUMEUP || code == KEY_UP) {
        sel = (sel + NITEMS - 1) % NITEMS;
        deadline = 0;
    } else if (code == KEY_VOLUMEDOWN || code == KEY_DOWN) {
        sel = (sel + 1) % NITEMS;
        deadline = 0;
    } else if (code == KEY_ENTER || code == KEY_PLAYPAUSE || code == KEY_PLAY) {
        deadline = 0;
        choose(sel);
    } else if (code == KEY_BACK || code == KEY_ESC) {
        deadline = 0;
    } else {
        deadline = 0;
    }
}

static void on_touch(int down) {
    blog("touch down=%d x=%d y=%d", down, tx, ty);
    if (mode == MODE_UMS) {
        int row = ums_hit(tx, ty);
        if (row < 0) return;
        if (!down) {
            ums_ui.focus = row;
            ums_activate(row);
        }
        return;
    }
    if (!down) {
        if (mode == MODE_LOG) {
            mode = MODE_MENU;
            deadline = 0;
            return;
        }
        int idx = hit_item(tx, ty);
        if (idx >= 0) {
            sel = idx;
            deadline = 0;
            choose(idx);
        }
    } else if (mode == MODE_LOG) {
        mode = MODE_MENU;
        deadline = 0;
    }
}

static void handle_ev(int fd, const struct input_event *ev) {
    (void)fd;
    if (ev->type == EV_ABS) {
        if (ev->code == ABS_MT_POSITION_X || ev->code == ABS_X)
            tx = ev->value * (W - 1) / abs_x_max;
        else if (ev->code == ABS_MT_POSITION_Y || ev->code == ABS_Y)
            ty = ev->value * (H - 1) / abs_y_max;
    } else if (ev->type == EV_KEY) {
        if (ev->code == BTN_TOUCH) on_touch(ev->value != 0);
        else on_key(ev->code, ev->value != 0);
    }
}

#ifdef BOOTUI_DUMP
/* Host-only layout preview: render one view into a PPM instead of driving the
 * Mali fbdev (the host build links present_stub.c).  Used to review the menu
 * geometry on 480x800 / 480x854 without a device. */
static void dump_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "dump: cannot write %s: %s\n", path, strerror(errno));
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    /* fb[] holds RGBA in a native-endian word (R in the low byte), see RGBA(). */
    for (int i = 0; i < W * H; i++) {
        uint32_t p = fb[i];
        fputc((int)(p & 0xff), f);
        fputc((int)((p >> 8) & 0xff), f);
        fputc((int)((p >> 16) & 0xff), f);
    }
    fclose(f);
}

static void dump_and_exit(void) {
    const char *out = getenv("BOOTUI_DUMP_PPM");
    if (!out || !*out) return;
    const char *view = getenv("BOOTUI_DUMP_VIEW");
    if (!view) view = "menu";
    deadline = 0;
    ums_ui.has_internal = ums_ui.has_emmc = ums_ui.has_sd = 1;
    if (!strcmp(view, "ums")) {
        mode = MODE_UMS;
        ums_ui.internal = 1;
        ums_ui.focus = UMS_ROW_INTERNAL;
    } else if (!strcmp(view, "ums-emmc")) {
        mode = MODE_UMS;
        ums_ui.emmc = 1;
        ums_ui.focus = UMS_ROW_EMMC;
    } else if (!strcmp(view, "ums-active")) {
        mode = MODE_UMS;
        ums_ui.active = 1;
        ums_ui.internal = 1;
        ums_ui.sd = 1;
        ums_ui.focus = UMS_ROW_ACTION;
    } else if (!strcmp(view, "ums-error")) {
        mode = MODE_UMS;
        ums_ui.internal = 1;
        ums_ui.focus = UMS_ROW_ACTION;
        ums_status("LUN0 did not attach");
    } else if (!strcmp(view, "log")) {
        mode = MODE_LOG;
    } else {
        mode = MODE_MENU;
        sel = 0;
    }
    if (mode == MODE_MENU) draw_menu();
    else if (mode == MODE_LOG) draw_log();
    else draw_ums();
    dump_ppm(out);
    _exit(0);
}
#endif

int main(void) {
    blog("start");
    int lock = open("/tmp/bootui.lock", O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (lock < 0) {
        blog("lock busy, exit");
        return 0;
    }
    if (present_init(W, H) != 0) {
        blog("present_init failed");
        return 1;
    }
    blog("egl ok");
    present_set_rotate(0);
    {
        int f = open("/tmp/bootui.ok", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) close(f);
    }

    def = read_default();
    sel = def;
    blog("default=%d", def);
    const char *to = getenv("BOOTUI_TIMEOUT");
    deadline_ms = to ? atoi(to) * 1000 : 10000;
    if (deadline_ms < 1000) deadline_ms = 10000;
    deadline = now_ms() + deadline_ms;
    load_log();
#ifdef BOOTUI_DUMP
    dump_and_exit();
#endif

    for (int i = 0; i < 16; i++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) {
            struct input_absinfo ai;
            if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0 &&
                ai.maximum > 0)
                abs_x_max = ai.maximum;
            else if (ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0 &&
                     ai.maximum > 0)
                abs_x_max = ai.maximum;
            if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ai) == 0 &&
                ai.maximum > 0)
                abs_y_max = ai.maximum;
            else if (ioctl(fd, EVIOCGABS(ABS_Y), &ai) == 0 &&
                     ai.maximum > 0)
                abs_y_max = ai.maximum;
            fds[nfds++] = fd;
            blog("input %s fd=%d abs=%dx%d", path, fd, abs_x_max, abs_y_max);
        }
    }

    for (;;) {
        static int frames = 0;
        if (mode == MODE_MENU) draw_menu();
        else if (mode == MODE_LOG) draw_log();
        else draw_ums();
        if (frames < 3 || frames % 50 == 0) blog("frame %d mode=%d sel=%d", frames, mode, sel);
        /* Mali fbdev is triple-buffered; push the same frame 3 times so all
           buffers show the same countdown instead of alternating seconds. */
        present_frame(fb);
        present_frame(fb);
        present_frame(fb);
        frames++;

        struct pollfd pf[16];
        int nf = nfds;
        for (int i = 0; i < nf; i++) pf[i] = (struct pollfd){fds[i], POLLIN, 0};
        int pr = nf ? poll(pf, nf, 100) : 100;
        if (pr > 0) {
            for (int i = 0; i < nf; i++) {
                if (!(pf[i].revents & POLLIN)) continue;
                struct input_event ev[32];
                int n = read(pf[i].fd, ev, sizeof ev);
                for (int k = 0; k < n / (int)sizeof(struct input_event); k++)
                    handle_ev(pf[i].fd, &ev[k]);
            }
        }

        if (mode == MODE_MENU && deadline && now_ms() >= deadline) {
            choose(def);
        }
        if (mode == MODE_LOG && log_count == 0) load_log();
    }
    return 0;
}
