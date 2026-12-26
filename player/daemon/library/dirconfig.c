/* dirconfig.c - parse/write the per-directory .musicos_rc file.
 *
 * See dirconfig.h.  The file is deliberately tiny and line-oriented so it can
 * be edited by hand and survives a library rebuild.  Unknown keys and comments
 * are preserved when the UI toggles library.ignore.
 */
#include "daemon/library/dirconfig.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static char *trim(char *s) {
    if (!s) return s;
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static void clean_dir(const char *dir, char *out, size_t cap) {
    if (!dir || !dir[0]) {
        if (cap) out[0] = 0;
        return;
    }
    snprintf(out, cap, "%s", dir);
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = 0;
}

static int file_path(const char *dir, char *out, size_t cap) {
    char clean[PATH_MAX];
    clean_dir(dir, clean, sizeof(clean));
    if (!clean[0]) return -1;
    int n = snprintf(out, cap, "%s/%s", clean, DIRCONFIG_NAME);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

static int value_true(const char *v) {
    return v && (!strcasecmp(v, "1") || !strcasecmp(v, "true") ||
                 !strcasecmp(v, "yes") || !strcasecmp(v, "on"));
}

/* Split "key = value"; returns 1 for a real key/value line. */
static int parse_line(char *line, char *key, size_t kcap,
                      char *val, size_t vcap) {
    char *s = trim(line);
    if (!s || !s[0] || s[0] == '#') return 0;
    char *eq = strchr(s, '=');
    if (!eq) return 0;
    *eq = 0;
    char *k = trim(s);
    char *v = trim(eq + 1);
    if (!k[0]) return 0;
    snprintf(key, kcap, "%s", k);
    snprintf(val, vcap, "%s", v);
    return 1;
}

int dirconfig_own_ignore(const char *dir) {
    char path[PATH_MAX];
    if (file_path(dir, path, sizeof(path)) != 0) return 0;
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    char line[512];
    int result = 0;
    while (fgets(line, sizeof(line), f)) {
        char key[64], val[128];
        if (!parse_line(line, key, sizeof(key), val, sizeof(val))) continue;
        if (!strcmp(key, "library.ignore")) result = value_true(val);
    }
    fclose(f);
    return result;
}

static int path_under_root(const char *path, const char *root) {
    if (!path || !root || !root[0]) return 0;
    size_t n = strlen(root);
    if (strncmp(path, root, n) != 0) return 0;
    return path[n] == 0 || path[n] == '/';
}

int dirconfig_effective(const char *dir) {
    char clean[PATH_MAX];
    clean_dir(dir, clean, sizeof(clean));
    if (!clean[0]) return 0;
    const char *roots[2] = { music_root(), music_sd_root() };
    for (int i = 0; i < 2; i++) {
        const char *root = roots[i];
        if (!root || !root[0] || !path_under_root(clean, root)) continue;
        char cur[PATH_MAX];
        snprintf(cur, sizeof(cur), "%s", clean);
        while (1) {
            if (dirconfig_own_ignore(cur)) return 1;
            if (!strcmp(cur, root)) break;
            char *slash = strrchr(cur, '/');
            if (!slash || slash <= cur) break;
            *slash = 0;
            if (!path_under_root(cur, root)) break;
        }
        return 0;
    }
    return 0;
}

int dirconfig_set_ignore(const char *dir, int on) {
    char clean[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    clean_dir(dir, clean, sizeof(clean));
    if (!clean[0] || file_path(clean, path, sizeof(path)) != 0) return -1;
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;

    FILE *in = fopen(path, "re");
    if (!in && errno != ENOENT) {
        LOG_I("library", "dirconfig read %s: %s\n", path, strerror(errno));
        return -1;
    }
    int had_file = in != NULL;

    FILE *out = fopen(tmp, "we");
    if (!out) {
        if (in) fclose(in);
        LOG_I("library", "dirconfig write %s: %s\n", path, strerror(errno));
        return -1;
    }

    int content = 0;
    int has_comment = 0;
    if (!had_file && on)
        fputs("# musicOS directory config\nversion=1\n", out);

    if (in) {
        char line[512];
        while (fgets(line, sizeof(line), in)) {
            char key[64], val[128];
            char copy[512];
            snprintf(copy, sizeof(copy), "%s", line);
            if (parse_line(copy, key, sizeof(key), val, sizeof(val)) &&
                !strcmp(key, "library.ignore")) {
                continue;
            }
            char *s = trim(line);
            if (s[0] == '#') has_comment = 1;
            else if (s[0]) content++;
            fputs(line, out);
            size_t len = strlen(line);
            if (len && line[len - 1] != '\n') fputc('\n', out);
        }
        fclose(in);
    }
    if (on) {
        fputs("library.ignore=1\n", out);
        content = 1;
    }

    int rc = 0;
    if (fflush(out) != 0 || fsync(fileno(out)) != 0) rc = -1;
    if (fclose(out) != 0) rc = -1;
    if (rc != 0) {
        unlink(tmp);
        LOG_I("library", "dirconfig sync %s: %s\n", path, strerror(errno));
        return -1;
    }

    if (!on && content == 0 && !has_comment) {
        unlink(tmp);
        if (had_file) unlink(path);
        return 0;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        LOG_I("library", "dirconfig rename %s: %s\n", path, strerror(errno));
        return -1;
    }
    return 0;
}

typedef struct {
    char (*paths)[DIRCONFIG_PATH_MAX];
    int max;
    int count;
} IgnoreList;

static void walk_ignored(const char *dir, int inherited, IgnoreList *out) {
    int own = dirconfig_own_ignore(dir);
    if (own && !inherited) {
        if (out->paths && out->count < out->max)
            snprintf(out->paths[out->count], DIRCONFIG_PATH_MAX, "%s", dir);
        out->count++;
        return;
    }
    if (inherited || own) return; /* parent already covers this subtree */

    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char full[PATH_MAX];
        int n = snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        walk_ignored(full, 0, out);
    }
    closedir(d);
}

/* True when `inner` is `outer` or lives below it: the SD root is usually a
 * subdirectory of the music root, and walking both would list every ignored
 * directory twice. */
static int root_within(const char *inner, const char *outer) {
    char ci[PATH_MAX], co[PATH_MAX];
    clean_dir(inner, ci, sizeof(ci));
    clean_dir(outer, co, sizeof(co));
    size_t n = strlen(co);
    if (n == 0) return 0;
    if (strncmp(ci, co, n) != 0) return 0;
    return ci[n] == 0 || ci[n] == '/';
}

static int list_walk(IgnoreList *out) {
    const char *roots[2] = { music_root(), music_sd_root() };
    for (int i = 0; i < 2; i++) {
        if (!roots[i] || !roots[i][0]) continue;
        /* The SD root often *is* the music root (or a symlink to it); walking
         * both would report every ignored directory twice. */
        int dup = 0;
        for (int j = 0; j < i; j++)
            if (roots[j] && roots[j][0] && root_within(roots[i], roots[j]))
                dup = 1;
        if (dup) continue;
        if (access(roots[i], R_OK) == 0) walk_ignored(roots[i], 0, out);
    }
    return out->count;
}

int dirconfig_list_ignored(char (*paths)[DIRCONFIG_PATH_MAX], int max) {
    IgnoreList out = { paths, max, 0 };
    return list_walk(&out);
}

int dirconfig_count_ignored(void) {
    IgnoreList out = { NULL, 0, 0 };
    return list_walk(&out);
}
