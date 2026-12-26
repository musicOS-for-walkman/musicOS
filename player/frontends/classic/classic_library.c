// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_library.c - in-memory album/artist/song/folder aggregation. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "classic_library.h"
#include "classic_i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static int ci_cmp(const char *a, const char *b) {
    return strcasecmp(a ? a : "", b ? b : "");
}

static int cmp_album(const void *pa, const void *pb) {
    const ClassicAlbum *a = (const ClassicAlbum *)pa;
    const ClassicAlbum *b = (const ClassicAlbum *)pb;
    int r = ci_cmp(classic_localize_unknown(a->name),
                   classic_localize_unknown(b->name));
    return r != 0 ? r : ci_cmp(classic_localize_unknown(a->artist),
                               classic_localize_unknown(b->artist));
}

static int cmp_artist(const void *pa, const void *pb) {
    const MfArtistInfo *a = (const MfArtistInfo *)pa;
    const MfArtistInfo *b = (const MfArtistInfo *)pb;
    return ci_cmp(classic_localize_unknown(a->name),
                  classic_localize_unknown(b->name));
}

static const MfClient *g_sort_mf;

static int cmp_song_idx(const void *pa, const void *pb) {
    int ia = *(const int *)pa;
    int ib = *(const int *)pb;
    const MfTrackInfo *ta = mf_lib_row_at(g_sort_mf, ia);
    const MfTrackInfo *tb = mf_lib_row_at(g_sort_mf, ib);
    if (!ta || !tb) return ia - ib;
    const char *na = ta->title[0] ? ta->title : ta->path;
    const char *nb = tb->title[0] ? tb->title : tb->path;
    return ci_cmp(na, nb);
}

static int cmp_album_track_idx(const void *pa, const void *pb) {
    int ia = *(const int *)pa;
    int ib = *(const int *)pb;
    const MfTrackInfo *ta = mf_lib_row_at(g_sort_mf, ia);
    const MfTrackInfo *tb = mf_lib_row_at(g_sort_mf, ib);
    if (!ta || !tb) return ia - ib;
    if (ta->disc_no != tb->disc_no) return ta->disc_no - tb->disc_no;
    if (ta->track_no != tb->track_no) return ta->track_no - tb->track_no;
    return ci_cmp(ta->title, tb->title);
}

static int cmp_folder_entry(const void *pa, const void *pb) {
    const ClassicFolderEntry *a = (const ClassicFolderEntry *)pa;
    const ClassicFolderEntry *b = (const ClassicFolderEntry *)pb;
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    return ci_cmp(a->name, b->name);
}

static int cmp_id_map(const void *pa, const void *pb) {
    const ClassicIdMap *a = (const ClassicIdMap *)pa;
    const ClassicIdMap *b = (const ClassicIdMap *)pb;
    if (a->track_id < b->track_id) return -1;
    if (a->track_id > b->track_id) return 1;
    return 0;
}

static bool track_has_artist(const MfTrackInfo *t, const char *artist) {
    if (!t || !artist || !artist[0]) return false;
    if (strcmp(artist, "@i18n:UNKNOWN_ARTIST") == 0 &&
        !t->artist[0] && !t->album_artist[0] && t->artist_count == 0)
        return true;
    if (t->artist[0] && ci_cmp(t->artist, artist) == 0) return true;
    if (t->album_artist[0] && ci_cmp(t->album_artist, artist) == 0) return true;
    for (int i = 0; i < t->artist_count && i < MF_MAX_TRACK_ARTISTS; i++) {
        if (ci_cmp(t->artists[i], artist) == 0) return true;
    }
    return false;
}

static const char *track_album_name(const MfTrackInfo *t) {
    return (t && t->album[0]) ? t->album : "@i18n:UNKNOWN_ALBUM";
}

static const char *track_album_artist(const MfTrackInfo *t) {
    if (!t) return "@i18n:UNKNOWN_ARTIST";
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return "@i18n:UNKNOWN_ARTIST";
}

static const char *track_cover_source(const MfTrackInfo *t) {
    if (!t) return "";
    return t->cover[0] ? t->cover : t->path;
}

ClassicLib *classic_lib_create(void) {
    return (ClassicLib *)calloc(1, sizeof(ClassicLib));
}

void classic_lib_destroy(ClassicLib *lib) {
    if (!lib) return;
    free(lib->albums);
    free(lib->artists);
    free(lib->songs);
    free(lib->id_map);
    free(lib->cover_albums);
    free(lib);
}

void classic_lib_rebuild(ClassicLib *lib, const MfClient *mf) {
    if (!lib || !mf) return;
    lib->generation = mf_lib_generation(mf);
    lib->album_count = 0;
    lib->artist_count = 0;
    lib->song_count = 0;
    lib->id_map_count = 0;
    lib->cover_album_count = 0;

    int total = mf_lib_page_count(mf);
    if (total <= 0) return;

    if (!lib->albums)
        lib->albums = (ClassicAlbum *)calloc(CLIB_MAX_ALBUMS, sizeof(*lib->albums));
    if (!lib->songs)
        lib->songs = (int *)calloc(CLIB_MAX_SONGS, sizeof(*lib->songs));
    if (!lib->id_map)
        lib->id_map = (ClassicIdMap *)calloc(CLIB_MAX_SONGS, sizeof(*lib->id_map));
    if (!lib->cover_albums)
        lib->cover_albums = (int *)calloc(CLIB_MAX_ALBUMS, sizeof(*lib->cover_albums));
    if (!lib->albums || !lib->songs || !lib->id_map || !lib->cover_albums) return;

    for (int i = 0; i < total; i++) {
        const MfTrackInfo *t = mf_lib_row_at(mf, i);
        if (!t) continue;
        if (lib->id_map_count < CLIB_MAX_SONGS) {
            lib->id_map[lib->id_map_count].track_id = t->id;
            lib->id_map[lib->id_map_count].lib_index = i;
            lib->id_map_count++;
        }
        if (t->ignored) continue;

        if (lib->song_count < CLIB_MAX_SONGS)
            lib->songs[lib->song_count++] = i;

        const char *alb = track_album_name(t);
        const char *art = track_album_artist(t);
        const char *cov = track_cover_source(t);
        int found = -1;
        for (int a = 0; a < lib->album_count; a++) {
            if (ci_cmp(lib->albums[a].name, alb) == 0) {
                found = a;
                break;
            }
        }
        if (found >= 0) {
            lib->albums[found].track_count++;
            if (!lib->albums[found].cover_src[0] && cov[0])
                snprintf(lib->albums[found].cover_src,
                         sizeof(lib->albums[found].cover_src), "%s", cov);
        } else if (lib->album_count < CLIB_MAX_ALBUMS) {
            ClassicAlbum *dst = &lib->albums[lib->album_count++];
            memset(dst, 0, sizeof(*dst));
            snprintf(dst->name, sizeof(dst->name), "%s", alb);
            snprintf(dst->artist, sizeof(dst->artist), "%s", art);
            snprintf(dst->cover_src, sizeof(dst->cover_src), "%s", cov);
            dst->track_count = 1;
        }
    }

    qsort(lib->albums, (size_t)lib->album_count, sizeof(*lib->albums), cmp_album);
    qsort(lib->id_map, (size_t)lib->id_map_count, sizeof(*lib->id_map), cmp_id_map);
    g_sort_mf = mf;
    qsort(lib->songs, (size_t)lib->song_count, sizeof(*lib->songs), cmp_song_idx);
    g_sort_mf = NULL;

    for (int a = 0; a < lib->album_count; a++) {
        if (lib->albums[a].cover_src[0])
            lib->cover_albums[lib->cover_album_count++] = a;
    }

    int ac = mf_lib_artist_count(mf);
    if (ac > CLIB_MAX_ARTISTS) ac = CLIB_MAX_ARTISTS;
    if (ac > 0) {
        if (!lib->artists)
            lib->artists = (MfArtistInfo *)calloc(CLIB_MAX_ARTISTS,
                                                  sizeof(*lib->artists));
        if (lib->artists) {
            for (int i = 0; i < ac; i++) {
                if (mf_lib_artist_at(mf, i, &lib->artists[lib->artist_count]))
                    lib->artist_count++;
            }
            qsort(lib->artists, (size_t)lib->artist_count,
                  sizeof(*lib->artists), cmp_artist);
        }
    }
}

int classic_lib_albums_for_artist(const ClassicLib *lib, const MfClient *mf,
                                  const char *artist, ClassicAlbum *out,
                                  int cap) {
    (void)lib;
    if (!mf || !artist || !artist[0] || !out || cap <= 0) return 0;
    int total = mf_lib_page_count(mf);
    int n = 0;
    for (int i = 0; i < total; i++) {
        const MfTrackInfo *t = mf_lib_row_at(mf, i);
        if (!t || t->ignored || !track_has_artist(t, artist)) continue;
        const char *alb = track_album_name(t);
        int found = -1;
        for (int a = 0; a < n; a++) {
            if (ci_cmp(out[a].name, alb) == 0) { found = a; break; }
        }
        if (found >= 0) {
            out[found].track_count++;
        } else if (n < cap) {
            memset(&out[n], 0, sizeof(out[n]));
            snprintf(out[n].name, sizeof(out[n].name), "%s", alb);
            snprintf(out[n].artist, sizeof(out[n].artist), "%s", artist);
            snprintf(out[n].cover_src, sizeof(out[n].cover_src), "%s",
                     track_cover_source(t));
            out[n].track_count = 1;
            n++;
        }
    }
    qsort(out, (size_t)n, sizeof(*out), cmp_album);
    return n;
}

int classic_lib_tracks_for_album(const ClassicLib *lib, const MfClient *mf,
                                 const char *album, const char *artist_opt,
                                 int *out_indices, int cap) {
    (void)lib;
    if (!mf || !album || !out_indices || cap <= 0) return 0;
    int total = mf_lib_page_count(mf);
    int n = 0;
    for (int i = 0; i < total && n < cap; i++) {
        const MfTrackInfo *t = mf_lib_row_at(mf, i);
        if (!t || t->ignored) continue;
        if (ci_cmp(track_album_name(t), album) != 0) continue;
        if (artist_opt && artist_opt[0] && !track_has_artist(t, artist_opt))
            continue;
        out_indices[n++] = i;
    }
    g_sort_mf = mf;
    qsort(out_indices, (size_t)n, sizeof(*out_indices), cmp_album_track_idx);
    g_sort_mf = NULL;
    return n;
}

int classic_lib_tracks_for_artist(const ClassicLib *lib, const MfClient *mf,
                                  const char *artist, int *out_indices,
                                  int cap) {
    (void)lib;
    if (!mf || !artist || !out_indices || cap <= 0) return 0;
    int total = mf_lib_page_count(mf);
    int n = 0;
    for (int i = 0; i < total && n < cap; i++) {
        const MfTrackInfo *t = mf_lib_row_at(mf, i);
        if (!t || t->ignored || !track_has_artist(t, artist)) continue;
        out_indices[n++] = i;
    }
    g_sort_mf = mf;
    qsort(out_indices, (size_t)n, sizeof(*out_indices), cmp_album_track_idx);
    g_sort_mf = NULL;
    return n;
}

static bool has_prefix(const char *path, const char *prefix, const char **rest) {
    size_t plen = strlen(prefix);
    if (plen == 0) {
        *rest = path;
        return true;
    }
    if (strncmp(path, prefix, plen) != 0) return false;
    if (path[plen] != '/') return false;
    *rest = path + plen + 1;
    return true;
}

int classic_lib_folder_entries(const MfClient *mf, const char *dir_prefix,
                               ClassicFolderEntry *out, int cap) {
    if (!mf || !out || cap <= 0) return 0;
    const char *pfx = dir_prefix ? dir_prefix : "";
    int total = mf_lib_page_count(mf);
    int n = 0;

    if (!pfx[0]) {
        /* Root view: expose distinct top storage roots (e.g. /contents/Music,
         * /contents_ext/MUSIC, or desktop music dir). */
        for (int i = 0; i < total; i++) {
            const MfTrackInfo *t = mf_lib_row_at(mf, i);
            if (!t || t->ignored || !t->path[0]) continue;
            const char *slash = strrchr(t->path, '/');
            if (!slash || slash == t->path) continue;
            char root[MF_MAX_PATH];
            if (strncmp(t->path, "/contents/Music/", 16) == 0)
                snprintf(root, sizeof(root), "/contents/Music");
            else if (strncmp(t->path, "/contents_ext/MUSIC/", 20) == 0)
                snprintf(root, sizeof(root), "/contents_ext/MUSIC");
            else {
                /* Group by parent directory up to 2 components on desktop */
                const char *p = t->path;
                int slashes = 0;
                const char *cut = slash;
                for (const char *q = p; q < slash; q++) {
                    if (*q == '/') {
                        slashes++;
                        if (slashes == 3) { cut = q; break; }
                    }
                }
                size_t len = (size_t)(cut - p);
                if (len >= sizeof(root)) len = sizeof(root) - 1;
                memcpy(root, p, len);
                root[len] = '\0';
            }
            if (mf_lib_dir_ignored(mf, root)) continue;
            bool dup = false;
            for (int k = 0; k < n; k++) {
                if (strcmp(out[k].full_path, root) == 0) { dup = true; break; }
            }
            if (!dup && n < cap) {
                memset(&out[n], 0, sizeof(out[n]));
                out[n].is_dir = true;
                out[n].lib_index = -1;
                snprintf(out[n].full_path, sizeof(out[n].full_path), "%s", root);
                if (strcmp(root, "/contents/Music") == 0)
                    snprintf(out[n].name, sizeof(out[n].name), "%s",
                             classic_tr("内部存储", "Internal Storage"));
                else if (strcmp(root, "/contents_ext/MUSIC") == 0)
                    snprintf(out[n].name, sizeof(out[n].name), "%s",
                             classic_tr("SD 卡", "SD Card"));
                else {
                    const char *bn = strrchr(root, '/');
                    snprintf(out[n].name, sizeof(out[n].name), "%.127s",
                             bn ? bn + 1 : root);
                }
                n++;
            }
        }
        qsort(out, (size_t)n, sizeof(*out), cmp_folder_entry);
        return n;
    }

    for (int i = 0; i < total; i++) {
        const MfTrackInfo *t = mf_lib_row_at(mf, i);
        if (!t || t->ignored || !t->path[0]) continue;
        const char *rest = NULL;
        if (!has_prefix(t->path, pfx, &rest) || !rest[0]) continue;
        const char *sub = strchr(rest, '/');
        if (sub) {
            char seg[128];
            size_t slen = (size_t)(sub - rest);
            if (slen >= sizeof(seg)) slen = sizeof(seg) - 1;
            memcpy(seg, rest, slen);
            seg[slen] = '\0';
            char full[MF_MAX_PATH];
            snprintf(full, sizeof(full), "%s/%s", pfx, seg);
            if (mf_lib_dir_ignored(mf, full)) continue;
            bool dup = false;
            for (int k = 0; k < n; k++) {
                if (out[k].is_dir && strcmp(out[k].full_path, full) == 0) {
                    dup = true;
                    break;
                }
            }
            if (!dup && n < cap) {
                memset(&out[n], 0, sizeof(out[n]));
                out[n].is_dir = true;
                out[n].lib_index = -1;
                snprintf(out[n].name, sizeof(out[n].name), "%s", seg);
                snprintf(out[n].full_path, sizeof(out[n].full_path), "%s", full);
                n++;
            }
        } else if (n < cap) {
            memset(&out[n], 0, sizeof(out[n]));
            out[n].is_dir = false;
            out[n].lib_index = i;
            snprintf(out[n].name, sizeof(out[n].name), "%.127s",
                     t->title[0] ? t->title : rest);
            snprintf(out[n].full_path, sizeof(out[n].full_path), "%s", t->path);
            n++;
        }
    }
    qsort(out, (size_t)n, sizeof(*out), cmp_folder_entry);
    return n;
}

bool classic_lib_showcase(const ClassicLib *lib, int rot_idx,
                          const char **cover_src, const char **album,
                          const char **artist) {
    if (!lib || lib->cover_album_count <= 0) return false;
    int slot = rot_idx % lib->cover_album_count;
    if (slot < 0) slot += lib->cover_album_count;
    const ClassicAlbum *a = &lib->albums[lib->cover_albums[slot]];
    if (cover_src) *cover_src = a->cover_src;
    if (album) *album = a->name;
    if (artist) *artist = a->artist;
    return true;
}

int classic_lib_find_id(const ClassicLib *lib, int32_t track_id) {
    if (!lib || !lib->id_map || lib->id_map_count <= 0) return -1;
    int lo = 0, hi = lib->id_map_count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int32_t id = lib->id_map[mid].track_id;
        if (id == track_id) return lib->id_map[mid].lib_index;
        if (id < track_id) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

void classic_lib_initial(const char *utf8, char out[8]) {
    out[0] = '#';
    out[1] = '\0';
    if (!utf8 || !utf8[0]) return;
    const unsigned char *s = (const unsigned char *)utf8;
    if (s[0] < 0x80u) {
        if (isalpha(s[0])) {
            out[0] = (char)toupper(s[0]);
            out[1] = '\0';
        } else {
            out[0] = '#';
            out[1] = '\0';
        }
        return;
    }
    /* Copy first UTF-8 codepoint (up to 4 bytes) for CJK initial badge. */
    int len = 1;
    if ((s[0] & 0xE0u) == 0xC0u) len = 2;
    else if ((s[0] & 0xF0u) == 0xE0u) len = 3;
    else if ((s[0] & 0xF8u) == 0xF0u) len = 4;
    for (int i = 0; i < len && s[i]; i++) out[i] = (char)s[i];
    out[len] = '\0';
}
