/* settings/page_logs.c - log file list and a read-only tail viewer.
 *
 * The device has no syslog daemon; the init scripts and player write a few
 * bounded files under /var/log and /contents/musicOS.  This page lists what
 * exists and shows at most the last 16 KiB, so opening a rotated/large log
 * never allocates the whole file.
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/ui/ui_transition.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOG_TAIL_MAX (16 * 1024)

static void log_size(long long bytes, char *out, size_t cap) {
    if (bytes >= 1024 * 1024)
        snprintf(out, cap, "%.1f MB", bytes / 1048576.0);
    else if (bytes >= 1024)
        snprintf(out, cap, "%.1f KB", bytes / 1024.0);
    else
        snprintf(out, cap, "%lld B", bytes);
}

static int log_already_listed(SettingsUI *s, const char *path) {
    for (int i = 0; i < s->log_count; i++)
        if (!strcmp(s->log_paths[i], path)) return 1;
    return 0;
}

static void log_add(SettingsUI *s, const char *path) {
    if (!s || !path || !path[0] || s->log_count >= 16) return;
    if (log_already_listed(s, path)) return;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return;
    snprintf(s->log_paths[s->log_count], sizeof(s->log_paths[0]), "%s", path);
    s->log_count++;
}

static int log_path_cmp(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void collect_logs(SettingsUI *s) {
    s->log_count = 0;
    static const char *fixed[] = {
        /* The player and power logs moved to /data (writable ext4, no VFAT
         * flash wear).  The /contents copies are only written when /data is
         * unavailable, so both are listed (2026-11-26 review P1-04). */
        "/opt3/musicOS/data/player.log",
        "/contents/musicOS/player/player.log",
        "/opt3/musicOS/data/power.log",
        "/contents/musicOS/power.log",
        "/opt3/musicOS/data/ums.log",
        "/opt3/musicOS/data/usbdac.log",
        "/opt3/musicOS/data/usbdac-guard.log",
        "/contents/musicOS/rootfs.log",
        "/var/log/nvp.log",
        "/var/log/bt.log",
        "/var/log/bt-launcher.log",
        "/var/log/messages",
    };
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
        log_add(s, fixed[i]);

#ifdef MUSICOS_HOST
    /* Do not expose the host's /var/log.  The desktop harness writes its
     * diagnostics next to the SQLite index instead. */
    char path[512];
    snprintf(path, sizeof(path), "%s/player.log", music_config_dir());
    log_add(s, path);
    snprintf(path, sizeof(path), "%s/power.log", music_config_dir());
    log_add(s, path);
#else
    DIR *d = opendir("/var/log");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && s->log_count < 16) {
            if (de->d_name[0] == '.') continue;
            char path[512];
            snprintf(path, sizeof(path), "/var/log/%s", de->d_name);
            log_add(s, path);
        }
        closedir(d);
    }
#endif
    if (s->log_count > 1)
        qsort(s->log_paths, (size_t)s->log_count,
              sizeof(s->log_paths[0]), log_path_cmp);
}

static void log_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(row);
    if (!s || i < 0 || i >= s->log_count || s->depth >= STACK_MAX ||
        ui_transition_busy()) return;
    settings_push_current(s, PAGE_LOG_VIEW);
    snprintf(s->log_path, sizeof(s->log_path), "%s", s->log_paths[i]);
    if (!ui_transition_page(s->overlay, s->host, +1,
                            (UiTransitionBuild)settings_build_page, s, NULL, NULL))
        settings_build_page(s);
}

void build_logs(SettingsUI *s) {
    collect_logs(s);
    int y = 12;
    y = add_section(s, y, TR(STR_SET_LOGS_SEC));
    if (s->log_count == 0) {
        lv_obj_t *empty = ui_label_new(s->host, TR(STR_SET_LOGS_EMPTY),
            s->fonts->text_base, C_DIM, 24, y + 24);
        lv_obj_set_width(empty, 432);
        return;
    }

    for (int i = 0; i < s->log_count; i++) {
        struct stat st;
        long long size = 0;
        if (stat(s->log_paths[i], &st) == 0) size = st.st_size;
        char value[32];
        log_size(size, value, sizeof(value));
        const char *name = strrchr(s->log_paths[i], '/');
        name = name ? name + 1 : s->log_paths[i];
        SettingsRow r = add_row(s, y, 92, LV_SYMBOL_FILE, name,
                                s->log_paths[i], value, 1, log_row_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        y += 92;
    }
}

static char *read_log_tail(const char *path, int *truncated) {
    if (truncated) *truncated = 0;
    FILE *f = fopen(path, "rbe");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long size = ftell(f);
    if (size < 0) {
        fclose(f);
        return NULL;
    }
    long start = size > LOG_TAIL_MAX ? size - LOG_TAIL_MAX : 0;
    if (truncated) *truncated = start > 0;
    if (fseek(f, start, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    size_t cap = (size_t)(size - start);
    char *buf = malloc(cap + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    buf[n] = 0;
    if (start > 0) {
        char *nl = strchr(buf, '\n');   /* drop the partial first line */
        if (nl) memmove(buf, nl + 1, strlen(nl + 1) + 1);
    }
    return buf;
}

void build_log_view(SettingsUI *s) {
    int y = 12;
    int truncated = 0;
    char *text = s->log_path[0] ? read_log_tail(s->log_path, &truncated) : NULL;
    if (!text) {
        lv_obj_t *err = ui_label_new(s->host, TR(STR_SET_LOGS_READ_ERR),
                                     s->fonts->text_base, C_WARN, 24, y);
        lv_obj_set_width(err, 432);
        return;
    }

    char hint[160];
    if (truncated)
        snprintf(hint, sizeof(hint), TR(STR_SET_LOGS_TAIL_FMT), LOG_TAIL_MAX / 1024);
    else
        snprintf(hint, sizeof(hint), TR(STR_SET_LOGS_BYTES_FMT), strlen(text));
    lv_obj_t *meta = ui_label_new(s->host, hint, s->fonts->text_sm, C_DIM, 24, y);
    lv_obj_set_width(meta, 432);
    y += 32;

    lv_obj_t *body = ui_label_new(s->host, text, s->fonts->text_xs, C_TEXT, 24, y);
    lv_obj_set_width(body, 432);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body, 2, 0);
    free(text);
}
