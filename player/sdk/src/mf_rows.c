/* sdk/src/mf_rows.c - parse library pages, ignored folders and playlists into
 * the staging replica. */
#include "mf_internal.h"

#include <string.h>

static int32_t json_i32(const JsonVal *obj, const char *key, int32_t dflt) {
    return (int32_t)json_int_or(json_get(obj, key), dflt);
}

static int64_t json_i64(const JsonVal *obj, const char *key, int64_t dflt) {
    return (int64_t)json_int_or(json_get(obj, key), dflt);
}

static bool json_boolv(const JsonVal *obj, const char *key, bool dflt) {
    const JsonVal *v = json_get(obj, key);
    if (!v) return dflt;
    if (v->type == JSON_BOOL) return v->bval != 0;
    if (v->type == JSON_NUM) return v->num != 0;
    return dflt;
}

/* ---- library replica (allocation/finalisation live in mf_library.c) --- */

/* `cap` keeps the length limits the fixed-size row had. */
static const char *pool_field(StrPool *p, const JsonVal *v, size_t cap,
                              bool shared) {
    char buf[MF_MAX_PATH] = "";
    mf__json_str(v, buf, cap < sizeof(buf) ? cap : sizeof(buf));
    return shared ? strpool_intern(p, buf) : strpool_add(p, buf);
}

static void parse_track(StrPool *p, const JsonVal *row, MfTrackInfo *t) {
    memset(t, 0, sizeof(*t));
    t->id = json_i32(row, "id", 0);
    t->uid = pool_field(p, json_get(row, "uid"), MF_MAX_TRACK_UID, false);
    t->path = pool_field(p, json_get(row, "path"), MF_MAX_PATH, false);
    t->title = pool_field(p, json_get(row, "title"), MF_MAX_TITLE, false);
    t->cover = pool_field(p, json_get(row, "cover"), MF_MAX_PATH, true);
    t->artist = pool_field(p, json_get(row, "artist"), MF_MAX_ARTIST, true);
    t->album = pool_field(p, json_get(row, "album"), MF_MAX_ALBUM, true);
    t->album_artist = pool_field(p, json_get(row, "album_artist"),
                                 MF_MAX_ARTIST, true);
    t->codec = pool_field(p, json_get(row, "codec"), MF_MAX_CODEC, true);
    t->format = pool_field(p, json_get(row, "format"), MF_MAX_CODEC, true);
    t->track_no = json_i32(row, "track_no", 0);
    t->disc_no = json_i32(row, "disc_no", 0);
    t->duration_ms = (int64_t)json_i32(row, "duration", 0) * 1000;
    t->file_size = json_i64(row, "file_size", 0);
    t->sample_rate = json_i32(row, "sample_rate", 0);
    t->channels = json_i32(row, "channels", 0);
    t->bit_depth = json_i32(row, "bit_depth", 0);
    t->ignored = json_boolv(row, "ignored", false);
    const JsonVal *artists = json_get(row, "artists");
    const char *names[MF_MAX_TRACK_ARTISTS];
    int n = 0;
    if (artists && artists->type == JSON_ARR) {
        for (const JsonVal *a = artists->child;
             a && n < MF_MAX_TRACK_ARTISTS; a = a->next) {
            char name[MF_MAX_ARTIST];
            if (!mf__json_str(a, name, sizeof(name))) continue;
            names[n++] = strpool_intern(p, name);
        }
    }
    if (n > 0) {
        const char **own = strpool_alloc(p, (size_t)n * sizeof(*own));
        if (own) memcpy(own, names, (size_t)n * sizeof(*own));
        else n = 0;
        t->artists = own;
    }
    t->artist_count = json_i32(row, "artist_count", n);
    if (t->artist_count > n) t->artist_count = n;
    if (t->artist_count < 0) t->artist_count = 0;
}

int mf__apply_library_page(MfClient *mf, int offset, const JsonVal *root,
                           const JsonVal *errv) {
    (void)errv;
    if (!root || root->type != JSON_OBJ || !mf->staging_lib) return -1;
    MfLibReplica *r = mf->staging_lib;
    char inst[MF_MAX_DAEMON_INSTANCE] = "";
    mf__json_str(json_get(root, "daemon_instance"), inst, sizeof(inst));
    long long gen = json_int_or(json_get(root, "generation"), -1);
    long long total = json_int_or(json_get(root, "total"), -1);
    long long page_off = json_int_or(json_get(root, "offset"), -1);
    if (strcmp(inst, r->commit.daemon_instance) != 0 ||
        gen < 0 || (uint32_t)gen != r->commit.library_generation ||
        total < 0 || total > r->capacity || page_off != offset) {
        r->valid = false;
        return -1;
    }
    r->total = total;
    r->visible = json_i64(root, "visible", r->visible);
    r->scanning = json_boolv(root, "scanning", r->scanning);
    const JsonVal *rows = json_get(root, "rows");
    int got = 0;
    if (rows && rows->type == JSON_ARR) {
        for (const JsonVal *row = rows->child; row; row = row->next) {
            int index = json_i32(row, "index", -1);
            /* library.list is ordered: a gap or a duplicate would leave a
             * hole in the replica, so reject the whole page. */
            if (index != offset + got || index >= r->capacity) {
                r->valid = false;
                return -1;
            }
            parse_track(r->pool, row, &r->tracks[index]);
            if (index >= r->count) r->count = index + 1;
            got++;
        }
    }
    if (offset + got > r->total) {
        r->valid = false;
        return -1;
    }
    r->valid = true;
    return got;
}

void mf__apply_dirs(MfClient *mf, const JsonVal *root) {
    if (!root || root->type != JSON_OBJ || !mf->staging_lib) return;
    MfLibReplica *r = mf->staging_lib;
    const JsonVal *arr = json_get(root, "ignored");
    int n = 0;
    if (arr && arr->type == JSON_ARR) {
        for (const JsonVal *v = arr->child;
             v && n < MF_MAX_IGNORED_DIRS; v = v->next) {
            if (!mf__json_str(v, r->ignored[n], sizeof(r->ignored[n])))
                continue;
            n++;
        }
    }
    r->ignored_count = n;
}

void mf__apply_playlists(MfClient *mf, const JsonVal *root) {
    if (!root || root->type != JSON_OBJ || !mf->staging_lib) return;
    MfLibReplica *r = mf->staging_lib;
    const JsonVal *arr = json_get(root, "items");
    int n = 0;
    if (arr && arr->type == JSON_ARR) {
        for (const JsonVal *it = arr->child;
             it && n < MF_MAX_PLAYLISTS; it = it->next) {
            MfPlaylistInfo *p = &r->playlists[n];
            memset(p, 0, sizeof(*p));
            p->id = json_i32(it, "id", 0);
            mf__json_str(json_get(it, "path"), p->path, sizeof(p->path));
            mf__json_str(json_get(it, "name"), p->name, sizeof(p->name));
            p->track_count = json_i32(it, "track_count", 0);
            n++;
        }
    }
    r->playlist_count = n;
}
