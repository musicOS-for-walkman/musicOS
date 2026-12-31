/* browser_m3u.c - m3u playlists: reading, counting, sorting and the list page.
 *
 * See browser_internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"

int m3u_count_entries(const char *path) {
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    char line[1024];
    int count = 0;
    int first = 1;
    while (fgets(line, sizeof(line), f)) {
        if (first) {
            first = 0;
            if ((unsigned char)line[0] == 0xef && (unsigned char)line[1] == 0xbb &&
                (unsigned char)line[2] == 0xbf)
                memmove(line, line + 3, strlen(line + 3) + 1);
        }
        ui_trim(line);
        if (!line[0] || line[0] == '#') continue;
        count++;
    }
    fclose(f);
    return count;
}

void m3u_add(BrowserUI *b, const char *path) {
    if (b->m3u_count >= B_MAX_M3U) return;
    M3UEntry *e = &b->m3u[b->m3u_count++];
    snprintf(e->path, sizeof(e->path), "%s", path);
    snprintf(e->name, sizeof(e->name), "%s", ui_base_name(path));
    char *dot = strrchr(e->name, '.');
    if (dot) *dot = 0;
    e->count = m3u_count_entries(path);
}

void scan_m3u_dir(BrowserUI *b, const char *dir, int depth) {
    if (depth > 3 || b->m3u_count >= B_MAX_M3U) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) scan_m3u_dir(b, path, depth + 1);
        else if (S_ISREG(st.st_mode) && ui_has_suffix(de->d_name, ".m3u"))
            m3u_add(b, path);
    }
    closedir(d);
}

void m3u_sort(BrowserUI *b) {
    for (int i = 1; i < b->m3u_count; i++) {
        M3UEntry key = b->m3u[i];
        int j = i - 1;
        while (j >= 0 && strcasecmp(b->m3u[j].name, key.name) > 0) {
            b->m3u[j + 1] = b->m3u[j];
            j--;
        }
        b->m3u[j + 1] = key;
    }
}

int m3u_load(BrowserUI *b, const char *path, int *out, int cap) {
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    char base[PATH_MAX], line[2048];
    ui_path_dirname(path, base, sizeof(base));
    int count = 0;
    int first = 1;

    while (fgets(line, sizeof(line), f) && count < cap) {
        if (first) {
            first = 0;
            if ((unsigned char)line[0] == 0xef && (unsigned char)line[1] == 0xbb &&
                (unsigned char)line[2] == 0xbf)
                memmove(line, line + 3, strlen(line + 3) + 1);
        }
        ui_trim(line);
        if (!line[0] || line[0] == '#') continue;

        for (char *p = line; *p; p++) if (*p == '\\') *p = '/';
        if (strstr(line, "://")) continue;

        char candidate[PATH_MAX];
        if (line[0] == '/') snprintf(candidate, sizeof(candidate), "%s", line);
        else snprintf(candidate, sizeof(candidate), "%s/%s", base, line);

        char resolved[PATH_MAX];
        const char *use = candidate;
        if (realpath(candidate, resolved)) use = resolved;

        int idx = ui_lib_find_path(use);
        if (idx < 0) idx = ui_lib_find_path(candidate);
        if (idx < 0) continue;

        int dup = 0;
        for (int i = 0; i < count; i++)
            if (out[i] == idx) { dup = 1; break; }
        if (!dup) out[count++] = idx;
    }
    fclose(f);
    return count;
}

void build_m3u_tracks(BrowserUI *b) {
    int *ids = b->queue_buf;   /* scratch until a queue is built */
    int n = ui_lib_playlist_track_ids(b->page.arg, ids, UI_LIB_MAX_TRACKS);
    if (n >= 0) {
        int mapped = 0;
        for (int i = 0; i < n; i++) {
            int idx = ui_lib_find_id(ids[i]);
            if (idx >= 0) b->sort_buf[mapped++] = idx;
        }
        n = mapped;
    } else {
        /* Not indexed yet (new file, failed scan): fall back to reading the
         * m3u once.  Normal edits refresh the DB row explicitly. */
        n = m3u_load(b, b->page.arg, b->sort_buf, UI_LIB_MAX_TRACKS);
    }
    if (n < 0) {
        set_empty(b, TR(STR_BR_EMPTY_M3U_UNREADABLE));
        return;
    }
    char sec[48];
    snprintf(sec, sizeof(sec), TR(STR_BR_COUNT_TRACKS), n);
    set_section(b, sec);
    if (n == 0) {
        set_empty(b, TR(STR_BR_EMPTY_M3U_NO_TRACKS));
        return;
    }
    for (int i = 0; i < n; i++) add_track_item(b, b->sort_buf[i], NULL);
}
