/* library/scan_walk.c - collect the files under a music root for the scanner. */
#include "daemon/library/internal.h"
#include "daemon/library/dirconfig.h"
#include "shared/log.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static int scan_list_add(ScanList *l, const char *path, int root, int ignored) {
    if (l->n >= l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        ScanItem *p = realloc(l->items, (size_t)cap * sizeof(*p));
        if (!p) return -1;
        l->items = p;
        l->cap = cap;
    }
    char *copy = strdup(path);
    if (!copy) return -1;
    l->items[l->n].path = copy;
    l->items[l->n].root = root;
    l->items[l->n].ignored = ignored;
    l->n++;
    return 0;
}

void scan_list_free(ScanList *l) {
    for (int i = 0; i < l->n; i++) free(l->items[i].path);
    free(l->items);
}

static int has_m3u_suffix(const char *name) {
    const char *e = strrchr(name, '.');
    return e && !strcasecmp(e, ".m3u");
}

void scan_dir(const char *dir, int root, int inherited_ignored,
              ScanList *list, ScanList *m3u) {
    int ignored = inherited_ignored;
    if (!ignored && dirconfig_own_ignore(dir)) {
        ignored = 1;
        library_note_ignored(dir);
    }
    DIR *d = opendir(dir);
    if (!d) {
        LOG_I("library", "scan: cannot open %s: %s\n", dir, strerror(errno));
        list->errors++;
        return;
    }
    for (;;) {
        /* NULL is also how readdir() reports an error; treating that as the
         * end would silently hide the folder and prune its tracks. */
        errno = 0;
        struct dirent *de = readdir(d);
        if (!de) {
            if (errno) {
                LOG_I("library", "scan: cannot read %s: %s\n", dir, strerror(errno));
                list->errors++;
            }
            break;
        }
        if (de->d_name[0] == '.') continue;
        char full[512];
        int n = snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) {
            list->errors++;
            continue;
        }
        struct stat st;
        if (stat(full, &st) != 0) {
            list->errors++;
            continue;
        }
        if (S_ISDIR(st.st_mode)) scan_dir(full, root, ignored, list, m3u);
        else if (S_ISREG(st.st_mode)) {
            if (has_audio_suffix(de->d_name)) {
                if (scan_list_add(list, full, root, ignored) != 0) list->errors++;
            } else if (has_m3u_suffix(de->d_name)) {
                if (scan_list_add(m3u, full, root, 0) != 0) list->errors++;
            }
        }
    }
    closedir(d);
}
