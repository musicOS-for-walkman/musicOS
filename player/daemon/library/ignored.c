/* library/ignored.c - ignored directories: the list and the toggle.
 *
 * The .musicos_rc dotfile decides (see dirconfig.h).  The *list* used to be
 * made by walking both music roots on every library.dirs request, on the
 * daemon's main thread; on a full exFAT card that took minutes and every
 * frontend timed out.  The scanner visits each directory anyway, so it notes
 * what it finds here.  Notes are only hints, kept in ignored.dirs across
 * restarts: each one is checked against its dotfile when the list is read.
 */
#include "daemon/library/internal.h"
#include "daemon/library/dirconfig.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char **g_dirs;               /* sorted by path_cmp */
static int g_n, g_cap, g_loaded, g_seeded;

static void notes_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/ignored.dirs", music_config_dir());
}

static int is_below(const char *path, const char *dir) {
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == 0 || path[n] == '/');
}

/* '/' sorts first, so everything below a directory follows it directly
 * ("A", "A/x", "A B"), which strcmp() does not guarantee. */
static int path_cmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    int x = *a == '/' ? 1 : (unsigned char)*a + (*a != 0);
    int y = *b == '/' ? 1 : (unsigned char)*b + (*b != 0);
    return x - y;
}

/* Returns 1 when the directory was not noted yet. */
static int add_locked(const char *dir) {
    int lo = 0, hi = g_n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int c = path_cmp(g_dirs[mid], dir);
        if (c == 0) return 0;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    if (g_n == g_cap) {
        int cap = g_cap ? g_cap * 2 : 32;
        char **p = realloc(g_dirs, (size_t)cap * sizeof(*p));
        if (!p) return 0;
        g_dirs = p;
        g_cap = cap;
    }
    char *copy = strdup(dir);
    if (!copy) return 0;
    memmove(&g_dirs[lo + 1], &g_dirs[lo], (size_t)(g_n - lo) * sizeof(*g_dirs));
    g_dirs[lo] = copy;
    g_n++;
    return 1;
}

static void load_locked(void) {
    if (g_loaded) return;
    g_loaded = 1;
    char path[512], line[DIRCONFIG_PATH_MAX + 2];
    notes_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0] == '/') add_locked(line);
    }
    fclose(f);
}

static void save_locked(void) {
    size_t cap = 1;
    for (int i = 0; i < g_n; i++) cap += strlen(g_dirs[i]) + 1;
    char *buf = malloc(cap);
    if (!buf) return;
    size_t k = 0;
    for (int i = 0; i < g_n; i++) {
        if (strchr(g_dirs[i], '\n')) continue;
        k += (size_t)snprintf(buf + k, cap - k, "%s\n", g_dirs[i]);
    }
    char path[512];
    notes_path(path, sizeof(path));
    if (fsutil_write_atomic(path, buf, k) != 0)
        LOG_I("library", "cannot write %s: %s\n", path, strerror(errno));
    free(buf);
}

void library_note_ignored(const char *dir) {
    pthread_mutex_lock(&g_mu);
    load_locked();
    if (add_locked(dir)) save_locked();
    pthread_mutex_unlock(&g_mu);
}

/* A library indexed before the notes existed still has its tracks.ignored
 * flags: find the directory each came from.  Usually there are none. */
static void seed_locked(void) {
    if (g_seeded) return;
    g_seeded = 1;
    int n = library_count(), added = 0;
    char last[512] = "";
    for (int i = 0; i < n; i++) {
        if (!g_lib.tracks[i].ignored) continue;
        const char *path = g_lib.tracks[i].path;
        if (last[0] && is_below(path, last)) continue;
        char dir[512];
        snprintf(dir, sizeof(dir), "%s", path);
        for (char *s; (s = strrchr(dir, '/')) && s != dir;) {
            *s = 0;
            if (!dirconfig_own_ignore(dir)) continue;
            added += add_locked(dir);
            snprintf(last, sizeof(last), "%s", dir);
            break;
        }
    }
    if (added) save_locked();
}

int library_list_ignored(char (*paths)[DIRCONFIG_PATH_MAX], int max) {
    int count = 0;
    const char *top = NULL;
    pthread_mutex_lock(&g_mu);
    load_locked();
    seed_locked();
    for (int i = 0; i < g_n; i++) {
        if (top && is_below(g_dirs[i], top)) continue;  /* parent covers it */
        if (!dirconfig_own_ignore(g_dirs[i])) continue; /* cleared or absent */
        top = g_dirs[i];
        if (paths && count < max)
            snprintf(paths[count], DIRCONFIG_PATH_MAX, "%s", top);
        count++;
    }
    pthread_mutex_unlock(&g_mu);
    return count;
}

int library_dir_ignored(const char *dir) {
    return dirconfig_effective(dir);
}

typedef struct {
    int id;
    int ignored;
} IgnoredRow;

static void path_dirname_local(const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s", path ? path : "");
    char *slash = strrchr(out, '/');
    if (slash && slash != out) *slash = 0;
}

int library_set_dir_ignored(const char *dir, int on) {
    if (!dir || !dir[0] || !g_lib.db || library_scanning()) return -1;
    if (dirconfig_set_ignore(dir, on) != 0) return -1;

    char clean[512];
    snprintf(clean, sizeof(clean), "%s", dir);
    size_t n = strlen(clean);
    while (n > 1 && clean[n - 1] == '/') clean[--n] = 0;
    if (on) library_note_ignored(clean);

    sqlite3_stmt *sel = NULL;
    if (sqlite3_prepare_v2(g_lib.db,
        "SELECT id, path FROM tracks WHERE path=? OR "
        "(substr(path,1,?)=? AND substr(path,?+1,1)='/')",
        -1, &sel, NULL) != SQLITE_OK)
        return -1;
    int len = (int)strlen(clean);
    sqlite3_bind_text(sel, 1, clean, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(sel, 2, len);
    sqlite3_bind_text(sel, 3, clean, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(sel, 4, len);

    IgnoredRow *rows = NULL;
    int count = 0, cap = 0, ok = 1, last_ignored = 0;
    char last[512] = "";
    while (sqlite3_step(sel) == SQLITE_ROW) {
        if (count >= cap) {
            int ncap = cap ? cap * 2 : 64;
            IgnoredRow *p = realloc(rows, (size_t)ncap * sizeof(*p));
            if (!p) { ok = 0; break; }
            rows = p;
            cap = ncap;
        }
        rows[count].id = sqlite3_column_int(sel, 0);
        const unsigned char *p = sqlite3_column_text(sel, 1);
        char parent[512];
        path_dirname_local((const char *)p, parent, sizeof(parent));
        /* Each check opens a file per ancestor: once per folder, not track. */
        if (strcmp(parent, last) != 0) {
            last_ignored = dirconfig_effective(parent) ? 1 : 0;
            snprintf(last, sizeof(last), "%s", parent);
        }
        rows[count].ignored = last_ignored;
        count++;
    }
    sqlite3_finalize(sel);
    if (!ok) { free(rows); return -1; }

    if (count > 0) {
        sqlite3_stmt *upd = NULL;
        if (sqlite3_prepare_v2(g_lib.db,
            "UPDATE tracks SET ignored=? WHERE id=?", -1, &upd, NULL) != SQLITE_OK) {
            free(rows);
            return -1;
        }
        db_exec(g_lib.db, "BEGIN IMMEDIATE");
        for (int i = 0; i < count; i++) {
            sqlite3_bind_int(upd, 1, rows[i].ignored);
            sqlite3_bind_int(upd, 2, rows[i].id);
            if (sqlite3_step(upd) != SQLITE_DONE) ok = 0;
            sqlite3_reset(upd);
            sqlite3_clear_bindings(upd);
        }
        sqlite3_finalize(upd);
        if (ok) db_exec(g_lib.db, "COMMIT");
        else db_exec(g_lib.db, "ROLLBACK");
    }
    free(rows);
    if (!ok) return -1;
    LOG_I("library", "dir ignore %s -> %d (%d tracks)\n", clean, on ? 1 : 0, count);
    return library_reload() < 0 ? -1 : 0;
}
