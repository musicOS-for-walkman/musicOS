/* taglib_probe.cpp - multi-value tag reading for the media library.
 *
 * FFmpeg 6.1 collapses repeated MP3 TXXX / MP4 freeform values to the first
 * value, so it cannot recover beets' ARTISTS list.  TagLib exposes a
 * format-independent PropertyMap; this file maps the handful of keys the
 * library needs (ADR-0019) and leaves decode/duration to media.c.
 */
#include "taglib_probe.h"

#include <taglib/fileref.h>
#include <taglib/id3v2header.h>
#include <taglib/id3v2tag.h>
#include <taglib/mpegfile.h>
#include <taglib/tag.h>
#include <taglib/tpropertymap.h>
#include <taglib/tstring.h>
#include <taglib/tstringlist.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

const TagLib::StringList *find_values(const TagLib::PropertyMap &props,
                                      const char *key) {
    auto it = props.find(TagLib::String(key));
    if (it == props.end() || it->second.isEmpty()) return nullptr;
    return &it->second;
}

TagLib::String first_value(const TagLib::PropertyMap &props, const char *key) {
    const TagLib::StringList *v = find_values(props, key);
    if (!v) return TagLib::String();
    for (const auto &s : *v) {
        TagLib::String t = s.stripWhiteSpace();
        if (!t.isEmpty()) return t;
    }
    return TagLib::String();
}

int parse_positive_int(const TagLib::PropertyMap &props, const char *key1,
                       const char *key2) {
    const TagLib::StringList *v = find_values(props, key1);
    if (!v && key2) v = find_values(props, key2);
    if (!v) return 0;
    for (const auto &s : *v) {
        const char *p = s.toCString(true);
        if (!p || !*p) continue;
        int n = std::atoi(p); /* also accepts "1/17" */
        if (n > 0) return n;
    }
    return 0;
}

void copy_string(char *dst, size_t cap, const TagLib::String &s) {
    dst[0] = 0;
    if (s.isEmpty()) return;
    std::string utf8 = s.to8Bit(true);
    if (!utf8.empty()) std::snprintf(dst, cap, "%s", utf8.c_str());
}

int copy_list(const TagLib::StringList *values,
              char out[][MEDIA_ARTIST_LEN], int max) {
    if (!values) return 0;
    int n = 0;
    for (const auto &s : *values) {
        if (n >= max) break;
        TagLib::String t = s.stripWhiteSpace();
        if (t.isEmpty()) continue;
        std::string utf8 = t.to8Bit(true);
        if (utf8.empty()) continue;
        std::snprintf(out[n], MEDIA_ARTIST_LEN, "%s", utf8.c_str());
        n++;
    }
    return n;
}

int copy_mbids(const TagLib::StringList *values,
               char out[][MEDIA_MBID_LEN], int max) {
    if (!values) return 0;
    int n = 0;
    for (const auto &s : *values) {
        if (n >= max) break;
        TagLib::String t = s.stripWhiteSpace();
        if (t.isEmpty()) continue;
        std::string utf8 = t.to8Bit(true);
        if (utf8.empty()) continue;
        std::snprintf(out[n], MEDIA_MBID_LEN, "%s", utf8.c_str());
        n++;
    }
    return n;
}

bool has_id3v23(TagLib::File *file) {
    auto *mpeg = dynamic_cast<TagLib::MPEG::File *>(file);
    if (!mpeg) return false;
    auto *tag = mpeg->ID3v2Tag(false);
    return tag && tag->header() && tag->header()->majorVersion() == 3;
}

} // namespace

extern "C" int taglib_probe(const char *path, MediaInfo *info) {
    if (!path || !info) return -1;

    TagLib::FileRef file(path, false);
    if (file.isNull() || !file.file() || !file.tag()) return -1;
    const TagLib::PropertyMap props = file.tag()->properties();

    /* Album artist: beets writes TPE2 / aART / ALBUMARTIST.  PropertyMap
     * normalises the common spellings, but keep the two aliases seen in real
     * FLAC files as a fallback. */
    TagLib::String album_artist = first_value(props, "ALBUMARTIST");
    if (album_artist.isEmpty()) album_artist = first_value(props, "ALBUM ARTIST");
    if (album_artist.isEmpty()) album_artist = first_value(props, "ALBUM_ARTIST");
    copy_string(info->album_artist, sizeof(info->album_artist), album_artist);

    info->track_no = parse_positive_int(props, "TRACKNUMBER", "TRACK");
    info->disc_no = parse_positive_int(props, "DISCNUMBER", "DISC");

    const TagLib::StringList *artists = find_values(props, "ARTISTS");
    info->artist_count = copy_list(artists, info->artists, MEDIA_MAX_ARTISTS);

    /* MBIDs are identity, not a gate: bind as many as line up and keep going
     * when the counts differ (ADR-0019). */
    const TagLib::StringList *mbids = find_values(props, "MUSICBRAINZ_ARTISTID");
    if (info->artist_count > 0) {
        info->artist_mbid_count =
            copy_mbids(mbids, info->artist_mbids, MEDIA_MAX_ARTISTS);
        if (info->artist_mbid_count > 0 &&
            info->artist_mbid_count != info->artist_count) {
            std::fprintf(stderr,
                         "[taglib] %s: %d ARTISTS but %d MUSICBRAINZ_ARTISTID; "
                         "binding the first %d\n",
                         path, info->artist_count, info->artist_mbid_count,
                         info->artist_mbid_count < info->artist_count
                             ? info->artist_mbid_count
                             : info->artist_count);
            if (info->artist_mbid_count > info->artist_count)
                info->artist_mbid_count = info->artist_count;
        }
    }

    /* ID3v2.3 joins multiple artists with "/" inside one TXXX value.  Do not
     * guess ("AC/DC"): split only on explicit lists, and make the degradation
     * visible in the log. */
    if (has_id3v23(file.file()) && info->artist_count == 1 &&
        std::strchr(info->artists[0], '/')) {
        std::fprintf(stderr,
                     "[taglib] %s: ID3v2.3 ARTISTS contains '/'; keeping the "
                     "joined value (no heuristic split)\n",
                     path);
    }

    return 0;
}
