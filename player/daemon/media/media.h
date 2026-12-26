#ifndef PLAYER_MEDIA_H
#define PLAYER_MEDIA_H

#include <stdint.h>

/* beets writes the canonical multi-artist list to ARTISTS (ID3v2.4 TXXX,
 * MP4 freeform or a multi-value Vorbis comment).  The sample library tops out
 * at 8 artists; keep the same bound for the snapshot/DB so the in-memory
 * structures stay fixed-size. */
#define MEDIA_MAX_ARTISTS 8
#define MEDIA_ARTIST_LEN 96
#define MEDIA_MBID_LEN 40

typedef struct {
    char title[128];
    char artist[128];             /* display credit, e.g. "A feat. B" */
    char album[128];
    char album_artist[128];
    char codec[16];
    char format[64];
    int duration;                 /* seconds */
    int rate;
    int channels;
    int bit_depth;                /* 0 when the container does not expose it */
    int track_no;
    int disc_no;

    /* Role 0 (track artist) list from ARTISTS.  artist_count == 0 means the
     * tag is absent: callers must treat the credit string as one artist and
     * must not split it heuristically (ADR-0019). */
    int artist_count;
    char artists[MEDIA_MAX_ARTISTS][MEDIA_ARTIST_LEN];
    int artist_mbid_count;
    char artist_mbids[MEDIA_MAX_ARTISTS][MEDIA_MBID_LEN];
} MediaInfo;

/* The single answer to "is this file an audio track this build can play?".
 *
 * Everything that lists music has to agree: the library scanner decides what
 * enters library.db and the file browser decides what looks playable.  They
 * used to carry two different suffix lists (10 vs 4 entries), so `.aac`,
 * `.ogg`, `.opus` and DSD showed up in the browser and then reported "不在曲库
 * 中" (2026-11-24 review LIB-01).  DSD (`.dsf`/`.dff`) is deliberately absent
 * until the native direct path is accepted (ADR-0092 D2.4). */
int media_is_audio_path(const char *name);

typedef struct MediaDecoder MediaDecoder;

struct MediaDecoder {
    int rate;
    int channels;
    /* Source bit depth, 16/24/32 (20-bit sources report 24: FFmpeg
     * left-justifies them into a 32-bit container).  Decoded samples are
     * interleaved int32 at full 32-bit scale. */
    int bits;
    void *priv;
    int (*read)(MediaDecoder *d, int32_t *dst, int max_frames);
    int (*seek)(MediaDecoder *d, double seconds);
    void (*close)(MediaDecoder *d);
};

MediaDecoder *media_decode_open(const char *path, double start_seconds);
/* Synthetic stereo test tone for the in-device volume calibration.  The
 * returned decoder never reaches EOF; samples are int32 at full 32-bit scale
 * (reported as 16-bit source so the normal S16 output path is used). */
MediaDecoder *media_decode_open_tone(int rate, double freq_hz, double dbfs);
int media_probe(const char *path, MediaInfo *info);
int media_export_cover(const char *path, char *out_path, int out_cap);

#endif
