// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_library.h - pure-memory O(N) library view-model over mf_library.h. */
#ifndef MUSICOS_CLASSIC_LIBRARY_H
#define MUSICOS_CLASSIC_LIBRARY_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf.h"

#define CLIB_MAX_ALBUMS 1024
#define CLIB_MAX_ARTISTS 512
#define CLIB_MAX_SONGS 8192
#define CLIB_MAX_FOLDER_ITEMS 512

typedef struct ClassicAlbum {
    char name[MF_MAX_ALBUM];
    char artist[MF_MAX_ARTIST];
    char cover_src[MF_MAX_PATH];
    int  track_count;
} ClassicAlbum;

typedef struct ClassicFolderEntry {
    bool is_dir;
    char name[128];
    char full_path[MF_MAX_PATH];
    int  lib_index; /* >= 0 for audio files, -1 for folders */
} ClassicFolderEntry;

typedef struct ClassicIdMap {
    int32_t track_id;
    int     lib_index;
} ClassicIdMap;

typedef struct ClassicLib {
    uint32_t     generation;
    int          album_count;
    ClassicAlbum *albums;
    int          artist_count;
    MfArtistInfo *artists;
    int          song_count;
    int         *songs;         /* replica indices sorted by title */
    int          id_map_count;
    ClassicIdMap *id_map;       /* sorted by track_id for O(log N) lookup */
    int          cover_album_count;
    int         *cover_albums;  /* indices into albums[] that have cover_src */
} ClassicLib;

ClassicLib *classic_lib_create(void);
void        classic_lib_destroy(ClassicLib *lib);

/* Rebuild in-memory aggregations from the committed SDK replica. */
void classic_lib_rebuild(ClassicLib *lib, const MfClient *mf);

int  classic_lib_albums_for_artist(const ClassicLib *lib, const MfClient *mf,
                                   const char *artist, ClassicAlbum *out,
                                   int cap);

int  classic_lib_tracks_for_album(const ClassicLib *lib, const MfClient *mf,
                                  const char *album, const char *artist_opt,
                                  int *out_indices, int cap);

int  classic_lib_tracks_for_artist(const ClassicLib *lib, const MfClient *mf,
                                   const char *artist, int *out_indices,
                                   int cap);

/* Immediate child directories & files under `dir_prefix` ("" = storage roots). */
int  classic_lib_folder_entries(const MfClient *mf, const char *dir_prefix,
                                ClassicFolderEntry *out, int cap);

/* Pick showcase album cover by rotating index; returns true if available. */
bool classic_lib_showcase(const ClassicLib *lib, int rot_idx,
                          const char **cover_src, const char **album,
                          const char **artist);

/* Map a daemon SQLite track id (from library.playlist_tracks) to its current
 * replica library_index; returns -1 when not found. */
int  classic_lib_find_id(const ClassicLib *lib, int32_t track_id);

/* Extract a short initial glyph/letter for the fast-scroll overlay badge. */
void classic_lib_initial(const char *utf8, char out[8]);

#endif /* MUSICOS_CLASSIC_LIBRARY_H */
