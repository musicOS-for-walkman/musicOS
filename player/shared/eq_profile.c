/* eq_profile.c - see eq_profile.h. */
#define _GNU_SOURCE
#include "shared/eq_profile.h"
#include "fsutil.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void set_err(char *err, size_t errn, const char *text) {
    if (err && errn) snprintf(err, errn, "%s", text ? text : "");
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static int valid_view(int v) { return v == 0 || v == 1; }
static int valid_family(int v) { return v == 0 || v == 1; }

/* ------------------------------------------------------------------ */
/* common file format                                                  */
/* ------------------------------------------------------------------ */

static int write_file(const EqState *st, const char *path, const char *name,
                      char *err, size_t errn) {
    char buf[1024];
    size_t used = 0;
    int n = snprintf(buf, sizeof(buf), "version=1\n");
    if (n < 0 || (size_t)n >= sizeof(buf)) goto too_long;
    used = (size_t)n;
    if (name && name[0]) {
        n = snprintf(buf + used, sizeof(buf) - used, "name=%s\n", name);
        if (n < 0 || (size_t)n >= sizeof(buf) - used) goto too_long;
        used += (size_t)n;
    }
    n = snprintf(buf + used, sizeof(buf) - used,
                 "updated=%ld\n"
                 "view=%d\n"
                 "family=%d\n"
                 "preamp_auto=%d\n"
                 "preamp_manual=%.4f\n",
                 (long)time(NULL), st->view == EQ_VIEW_PRO ? 1 : 0,
                 st->family == EQ_FAMILY_48K ? 1 : 0,
                 st->preamp_auto ? 1 : 0, st->preamp_manual);
    if (n < 0 || (size_t)n >= sizeof(buf) - used) goto too_long;
    used += (size_t)n;
    for (int i = 0; i < EQ_BANDS; i++) {
        const EqBand *b = &st->band[i];
        n = snprintf(buf + used, sizeof(buf) - used,
                     "band%d=%d,%.4f,%.4f,%.4f,%d\n", i, (int)b->type, b->fc,
                     b->q, b->gain, b->on ? 1 : 0);
        if (n < 0 || (size_t)n >= sizeof(buf) - used) goto too_long;
        used += (size_t)n;
    }
    if (fsutil_write_atomic(path, buf, used) != 0) {
        set_err(err, errn, "@i18n:EQ_PROF_SAVE_ERR");
        return -1;
    }
    return 0;

too_long:
    set_err(err, errn, "@i18n:EQ_PROF_TOO_LARGE");
    return -1;
}

/* Parses one v1 file.  Unknown keys (including name/updated) are ignored for
 * forward compatibility; an optional `name_out` receives the name line. */
static int parse_file(const char *path, EqState *out, char *name_out,
                      size_t namen, char *err, size_t errn) {
    FILE *f = fopen(path, "re");
    if (!f) return errno == ENOENT ? 1 : -1;

    EqState tmp;
    eq_state_init(&tmp);
    if (name_out && namen) name_out[0] = 0;
    int version = 0, seen_bands = 0, seen_view = 0, seen_family = 0;
    int seen_auto = 0, seen_manual = 0;
    char line[256];
    int bad = 0;
    while (!bad && fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        if (!*s || *s == '#') continue;
        char *key = NULL, *val = NULL;
        if (fsutil_split_kv(s, &key, &val) != 0) { bad = 1; break; }

        if (!strcmp(key, "version")) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (!end || *end || v != 1) bad = 1;
            else version = (int)v;
        } else if (!strcmp(key, "name")) {
            if (name_out && namen)
                snprintf(name_out, namen, "%s", val);
        } else if (!strcmp(key, "view")) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (!end || *end || !valid_view((int)v)) bad = 1;
            else { tmp.view = (EqView)v; seen_view = 1; }
        } else if (!strcmp(key, "family")) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (!end || *end || !valid_family((int)v)) bad = 1;
            else { tmp.family = (EqFamily)v; seen_family = 1; }
        } else if (!strcmp(key, "preamp_auto")) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (!end || *end || (v != 0 && v != 1)) bad = 1;
            else { tmp.preamp_auto = (int)v; seen_auto = 1; }
        } else if (!strcmp(key, "preamp_manual")) {
            char *end = NULL;
            double v = strtod(val, &end);
            if (!end || *end || !isfinite(v) || v < -24.0 || v > 0.0) bad = 1;
            else { tmp.preamp_manual = v; seen_manual = 1; }
        } else if (!strncmp(key, "band", 4)) {
            char *end = NULL;
            long idx = strtol(key + 4, &end, 10);
            if (!end || *end || idx < 0 || idx >= EQ_BANDS) { bad = 1; break; }
            int type = 0, on = 0, used = 0;
            double fc = 0.0, q = 0.0, gain = 0.0;
            if (sscanf(val, "%d,%lf,%lf,%lf,%d%n", &type, &fc, &q, &gain,
                       &on, &used) != 5 || val[used] != 0) {
                bad = 1;
                break;
            }
            if (type < 0 || type >= EQ_TYPE_COUNT || (on != 0 && on != 1) ||
                !isfinite(fc) || fc < 20.0 || fc > 20000.0 ||
                !isfinite(q) || q < 0.1 || q > 10.0 ||
                !isfinite(gain) || gain < -12.0 || gain > 12.0) {
                bad = 1;
                break;
            }
            tmp.band[idx].type = (EqType)type;
            tmp.band[idx].fc = fc;
            tmp.band[idx].q = q;
            tmp.band[idx].gain = gain;
            tmp.band[idx].on = on;
            seen_bands++;
        }
    }
    fclose(f);
    if (bad || version != 1 || seen_bands != EQ_BANDS || !seen_view ||
        !seen_family || !seen_auto || !seen_manual) {
        set_err(err, errn, "@i18n:EQ_PROF_INVALID");
        return -1;
    }
    tmp.dirty = 0;
    *out = tmp;
    set_err(err, errn, "");
    return 0;
}

int eq_profile_save(const EqState *st, const char *dir, char *err,
                    size_t errn) {
    if (!st || !dir || !dir[0]) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    if (fsutil_mkdir_p(dir) != 0) {
        set_err(err, errn, "@i18n:EQ_PROF_MKDIR");
        return -1;
    }
    char path[640];
    snprintf(path, sizeof(path), "%s/current.conf", dir);
    return write_file(st, path, NULL, err, errn);
}

int eq_profile_load(EqState *st, const char *dir, char *err, size_t errn) {
    if (!st || !dir || !dir[0]) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char path[640];
    snprintf(path, sizeof(path), "%s/current.conf", dir);
    return parse_file(path, st, NULL, 0, err, errn);
}

/* ------------------------------------------------------------------ */
/* named profile store                                                 */
/* ------------------------------------------------------------------ */

static int id_valid(const char *id) {
    if (!id || id[0] != 'p' || !id[1]) return 0;
    for (const char *p = id + 1; *p; p++)
        if (!isdigit((unsigned char)*p)) return 0;
    return strlen(id) < sizeof(((EqProfileInfo *)0)->id);
}

static void profiles_dir(const char *dir, char *out, size_t n) {
    snprintf(out, n, "%s/profiles", dir);
}

static void profile_path(const char *dir, const char *id, char *out, size_t n) {
    snprintf(out, n, "%s/profiles/%s.conf", dir, id);
}

static int copy_name(const char *name, char out[EQ_PROFILE_NAME_MAX + 1],
                     char *err, size_t errn) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s", name ? name : "");
    char *s = trim(tmp);
    if (!eq_profile_name_valid(s, err, errn)) return -1;
    snprintf(out, EQ_PROFILE_NAME_MAX + 1, "%s", s);
    return 0;
}

int eq_profile_name_valid(const char *name, char *err, size_t errn) {
    if (!name || !name[0]) {
        set_err(err, errn, "@i18n:EQ_PROF_EMPTY_NAME");
        return 0;
    }
    size_t n = strlen(name);
    if (n > EQ_PROFILE_NAME_MAX) {
        set_err(err, errn, "@i18n:EQ_PROF_NAME_LONG");
        return 0;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        if (*p < 0x20 || *p == 0x7f) {
            set_err(err, errn, "@i18n:EQ_PROF_NAME_BAD");
            return 0;
        }
    }
    set_err(err, errn, "");
    return 1;
}

static int next_id(const char *dir, char *out, size_t n, char *err,
                   size_t errn) {
    char pdir[640];
    profiles_dir(dir, pdir, sizeof(pdir));
    unsigned long max = 0;
    DIR *d = opendir(pdir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            unsigned long v = 0;
            char extra = 0;
            if (sscanf(de->d_name, "p%lu.conf%c", &v, &extra) == 1) {
                if (v > max) max = v;
            }
        }
        closedir(d);
    }
    if (max >= 9999) {
        set_err(err, errn, "@i18n:EQ_PROF_LIMIT");
        return -1;
    }
    snprintf(out, n, "p%04lu", max + 1);
    return 0;
}

static int name_taken(const char *dir, const char *name, const char *exclude_id,
                      int *taken, char *err, size_t errn) {
    EqProfileInfo list[EQ_PROFILE_MAX];
    int count = 0;
    if (eq_profile_store_list(dir, list, EQ_PROFILE_MAX, &count, err, errn) != 0)
        return -1;
    *taken = 0;
    for (int i = 0; i < count; i++) {
        if (exclude_id && !strcmp(list[i].id, exclude_id)) continue;
        if (!strcasecmp(list[i].name, name)) {
            *taken = 1;
            break;
        }
    }
    return 0;
}

static int profile_info_cmp(const void *a, const void *b) {
    const EqProfileInfo *x = a, *y = b;
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->id, y->id);
}

int eq_profile_store_list(const char *dir, EqProfileInfo *out, int max,
                          int *count, char *err, size_t errn) {
    if (!dir || !out || max <= 0) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    *count = 0;
    char pdir[640];
    profiles_dir(dir, pdir, sizeof(pdir));
    DIR *d = opendir(pdir);
    if (!d) {
        if (errno == ENOENT) {
            set_err(err, errn, "");
            return 0;
        }
        set_err(err, errn, "@i18n:EQ_PROF_READDIR");
        return -1;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && *count < max) {
        char id[16];
        size_t n = strlen(de->d_name);
        if (n < 8 || n - 5 >= sizeof(id) ||
            strcmp(de->d_name + n - 5, ".conf"))
            continue;
        snprintf(id, sizeof(id), "%.*s", (int)(n - 5), de->d_name);
        if (!id_valid(id)) continue;
        char path[672];
        profile_path(dir, id, path, sizeof(path));
        EqState st;
        char name[EQ_PROFILE_NAME_MAX + 1];
        char perr[160];
        if (parse_file(path, &st, name, sizeof(name), perr, sizeof(perr)) != 0)
            continue;
        EqProfileInfo *pi = &out[(*count)++];
        memset(pi, 0, sizeof(*pi));
        snprintf(pi->id, sizeof(pi->id), "%s", id);
        snprintf(pi->name, sizeof(pi->name), "%s",
                 name[0] ? name : id);
        for (int i = 0; i < EQ_BANDS; i++) pi->enabled += st.band[i].on ? 1 : 0;
    }
    closedir(d);

    qsort(out, (size_t)*count, sizeof(*out), profile_info_cmp);
    set_err(err, errn, "");
    return 0;
}

int eq_profile_store_load(EqState *st, const char *dir, const char *id,
                          char *err, size_t errn) {
    if (!st || !dir || !id_valid(id)) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char path[672];
    profile_path(dir, id, path, sizeof(path));
    return parse_file(path, st, NULL, 0, err, errn);
}

int eq_profile_store_save_as(const EqState *st, const char *dir,
                             const char *name, char *id_out, size_t idn,
                             char *err, size_t errn) {
    if (!st || !dir || !dir[0]) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char clean[EQ_PROFILE_NAME_MAX + 1];
    if (copy_name(name, clean, err, errn) != 0) return -1;
    EqProfileInfo existing[EQ_PROFILE_MAX];
    int used = 0;
    if (eq_profile_store_list(dir, existing, EQ_PROFILE_MAX, &used, err,
                              errn) != 0)
        return -1;
    if (used >= EQ_PROFILE_MAX) {
        set_err(err, errn, "@i18n:EQ_PROF_LIMIT");
        return -1;
    }
    int taken = 0;
    if (name_taken(dir, clean, NULL, &taken, err, errn) != 0) return -1;
    if (taken) {
        set_err(err, errn, "@i18n:EQ_PROF_DUP");
        return -1;
    }
    char pdir[640];
    profiles_dir(dir, pdir, sizeof(pdir));
    if (fsutil_mkdir_p(pdir) != 0) {
        set_err(err, errn, "@i18n:EQ_PROF_MKDIR");
        return -1;
    }
    char id[16];
    if (next_id(dir, id, sizeof(id), err, errn) != 0) return -1;
    char path[672];
    profile_path(dir, id, path, sizeof(path));
    if (write_file(st, path, clean, err, errn) != 0) return -1;
    if (eq_profile_store_active_set(dir, id, clean, err, errn) != 0) {
        unlink(path);
        return -1;
    }
    if (id_out && idn) snprintf(id_out, idn, "%s", id);
    return 0;
}

int eq_profile_store_update(const EqState *st, const char *dir,
                            const char *id, char *err, size_t errn) {
    if (!st || !dir || !id_valid(id)) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char path[672];
    profile_path(dir, id, path, sizeof(path));
    EqState old;
    char name[EQ_PROFILE_NAME_MAX + 1];
    int rc = parse_file(path, &old, name, sizeof(name), err, errn);
    if (rc != 0) {
        if (rc == 1) set_err(err, errn, "@i18n:EQ_PROF_NOT_FOUND");
        return -1;
    }
    return write_file(st, path, name, err, errn);
}

int eq_profile_store_rename(const char *dir, const char *id,
                            const char *name, char *err, size_t errn) {
    if (!dir || !id_valid(id)) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char clean[EQ_PROFILE_NAME_MAX + 1];
    if (copy_name(name, clean, err, errn) != 0) return -1;
    int taken = 0;
    if (name_taken(dir, clean, id, &taken, err, errn) != 0) return -1;
    if (taken) {
        set_err(err, errn, "@i18n:EQ_PROF_DUP");
        return -1;
    }
    char path[672];
    profile_path(dir, id, path, sizeof(path));
    EqState st;
    char old_name[EQ_PROFILE_NAME_MAX + 1];
    int rc = parse_file(path, &st, old_name, sizeof(old_name), err, errn);
    if (rc != 0) {
        if (rc == 1) set_err(err, errn, "@i18n:EQ_PROF_NOT_FOUND");
        return -1;
    }
    if (write_file(&st, path, clean, err, errn) != 0) return -1;

    char aid[16], aname[EQ_PROFILE_NAME_MAX + 1];
    if (eq_profile_store_active_load(dir, aid, sizeof(aid), aname,
                                     sizeof(aname)) == 0 &&
        !strcmp(aid, id)) {
        if (eq_profile_store_active_set(dir, id, clean, err, errn) != 0)
            return -1;
    }
    return 0;
}

int eq_profile_store_delete(const char *dir, const char *id, char *err,
                            size_t errn) {
    if (!dir || !id_valid(id)) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char path[672];
    profile_path(dir, id, path, sizeof(path));
    if (unlink(path) != 0) {
        set_err(err, errn, errno == ENOENT ? "@i18n:EQ_PROF_NOT_FOUND" : "@i18n:EQ_PROF_DEL_ERR");
        return -1;
    }
    char aid[16], aname[EQ_PROFILE_NAME_MAX + 1];
    if (eq_profile_store_active_load(dir, aid, sizeof(aid), aname,
                                     sizeof(aname)) == 0 &&
        !strcmp(aid, id))
        eq_profile_store_active_clear(dir);
    set_err(err, errn, "");
    return 0;
}

/* ------------------------------------------------------------------ */
/* active profile pointer                                              */
/* ------------------------------------------------------------------ */

static void active_path(const char *dir, char *out, size_t n) {
    snprintf(out, n, "%s/active.conf", dir);
}

int eq_profile_store_active_load(const char *dir, char *id_out, size_t idn,
                                 char *name_out, size_t namen) {
    if (id_out && idn) id_out[0] = 0;
    if (name_out && namen) name_out[0] = 0;
    if (!dir || !dir[0]) return 1;
    char path[640];
    active_path(dir, path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) return 1;
    char id[16] = "", name[EQ_PROFILE_NAME_MAX + 1] = "";
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *val = NULL;
        if (fsutil_split_kv(line, &key, &val) != 0) continue;
        if (!strcmp(key, "id")) snprintf(id, sizeof(id), "%s", val);
        else if (!strcmp(key, "name")) snprintf(name, sizeof(name), "%s", val);
    }
    fclose(f);
    if (!id_valid(id)) return 1;
    char pp[672];
    profile_path(dir, id, pp, sizeof(pp));
    if (access(pp, F_OK) != 0) {
        eq_profile_store_active_clear(dir);
        return 1;
    }
    if (!name[0]) {
        EqState st;
        char perr[160];
        if (parse_file(pp, &st, name, sizeof(name), perr, sizeof(perr)) != 0)
            name[0] = 0;
    }
    if (id_out && idn) snprintf(id_out, idn, "%s", id);
    if (name_out && namen) snprintf(name_out, namen, "%s", name);
    return 0;
}

int eq_profile_store_active_set(const char *dir, const char *id,
                                const char *name, char *err, size_t errn) {
    if (!dir || !id_valid(id)) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    char path[640];
    active_path(dir, path, sizeof(path));
    char buf[256];
    int n;
    if (name && name[0])
        n = snprintf(buf, sizeof(buf), "id=%s\nname=%s\n", id, name);
    else
        n = snprintf(buf, sizeof(buf), "id=%s\n", id);
    if (n < 0 || n >= (int)sizeof(buf) ||
        fsutil_write_atomic(path, buf, (size_t)n) != 0) {
        set_err(err, errn, "@i18n:EQ_PROF_ACTIVE_ERR");
        return -1;
    }
    set_err(err, errn, "");
    return 0;
}

void eq_profile_store_active_clear(const char *dir) {
    if (!dir || !dir[0]) return;
    char path[640];
    active_path(dir, path, sizeof(path));
    unlink(path);
}
