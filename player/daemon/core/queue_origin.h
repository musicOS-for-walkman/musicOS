/* queue_origin.h - where a temporary play queue was started from.
 *
 * The queue itself stores library indices, so after the source page closes we
 * cannot reopen it by index.  Lives in core/ (ADR-0098): the play queue owns
 * it, and a frontend only reads it.  This small descriptor records the page kind, its
 * key (album/artist/folder/m3u path) and the scroll position at the moment the
 * user tapped a track.  The "正在播放" page uses it for the jump-back button.
 */
#ifndef PLAYER_CORE_QUEUE_ORIGIN_H
#define PLAYER_CORE_QUEUE_ORIGIN_H

typedef enum {
    QUEUE_ORIGIN_NONE = 0,
    QUEUE_ORIGIN_LIB_TRACKS,
    QUEUE_ORIGIN_LIB_ALBUM,
    QUEUE_ORIGIN_LIB_ARTIST,
    QUEUE_ORIGIN_LIB_HIRES_TRACKS,
    QUEUE_ORIGIN_LIB_HIRES_ALBUM,
    QUEUE_ORIGIN_LIB_HIRES_ARTIST,
    QUEUE_ORIGIN_FILES_DIR,
    QUEUE_ORIGIN_M3U
} QueueOriginKind;

typedef struct {
    int kind;
    char arg[512];   /* album/artist key, folder path or m3u path */
    char arg2[128];  /* album artist for QUEUE_ORIGIN_LIB_ALBUM */
    int scroll_y;        /* scroll container offset when the track was tapped */
    int parent_scroll_y; /* offset of the parent page, for Back after a jump */
    char trail[256];     /* route to the page; opaque to the daemon */
    int focus;           /* row that was tapped, for diagnostics/focus helpers */
} QueueOrigin;

#endif /* PLAYER_CORE_QUEUE_ORIGIN_H */
