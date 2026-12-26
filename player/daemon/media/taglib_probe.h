#ifndef PLAYER_TAGLIB_PROBE_H
#define PLAYER_TAGLIB_PROBE_H

#include "media.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fill the tag-only fields of *info using TagLib (ARTISTS, albumartist,
 * TRACKNUMBER, DISCNUMBER, MUSICBRAINZ_ARTISTID).  FFmpeg still owns
 * decode/duration/codec fields.  Returns 0 when the file was opened,
 * -1 when TagLib cannot read it; a readable file with no tags is success
 * and leaves artist_count at 0. */
int taglib_probe(const char *path, MediaInfo *info);

#ifdef __cplusplus
}
#endif

#endif
