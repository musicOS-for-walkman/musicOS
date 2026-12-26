/* page_trackinfo.h - the "song information" bottom sheet.
 *
 * Long-pressing the album art on the compact/expanded player opens this sheet
 * over the player layer.  It is a read-only snapshot of the track row that
 * was playing when it opened: title, every role-0 artist, album, album artist,
 * track/disc numbers, technical audio parameters (including the measured
 * loudness from loudness.db), and the file location.
 *
 * Rows that can become a library index entry (artist, album, album artist) get
 * a trailing chevron and report the tap through TrackInfoHooks.  Navigation is
 * deliberately not implemented here: the sheet closes first, then the host
 * decides where to go.  Bit rate, sample rate, path and the rest are plain
 * rows with no chevron.
 *
 * The sheet is modal (a dim scrim covers the player) but it is not a page: it
 * does not touch PlayerUI.page_depth and the global status bar stays visible.
 */
#ifndef PLAYER_PAGE_TRACKINFO_H
#define PLAYER_PAGE_TRACKINFO_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_library.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct TrackInfoSheet TrackInfoSheet;

typedef struct {
    /* Artist row tapped.  `artist` is one role-0 ARTISTS name, or the display
     * credit when the file has no ARTISTS tag.  The player reopens
     * 资料库 → 艺术家详情 through browser_ui_open_origin(). */
    void (*on_open_artist)(void *ctx, const char *artist);
    /* Album row tapped.  `album_artist` is the grouping key (tag value, or the
     * track artist fallback) and may be empty only for a missing tag. */
    void (*on_open_album)(void *ctx, const char *album, const char *album_artist);
    /* File-name row tapped.  The host closes the sheet and opens the file
     * browser at the track's parent directory. */
    void (*on_open_file_dir)(void *ctx, const char *path);
    /* Output container actually opened by the audio engine (16/24/32), or 0
     * when no stream is open.  0 also hides the 输出格式 row, which keeps the
     * deterministic --dump frames unchanged (no audio is opened there). */
    int (*output_bits)(void);
    /* Source bit depth of the open stream (16/24/32), or 0 when unknown.
     * Used only when the library metadata has no depth (e.g. a file played
     * with --audio-file), so the 输出格式 row can still say 降级/原生. */
    int (*source_bits)(void);
    /* Optional toast for shortcut actions (e.g. "已添加到播放列表"). */
    void (*on_toast)(void *ctx, const char *text);
    void *ctx;
} TrackInfoHooks;

/* `parent` is the player content layer (480 x UI_CONTENT_H).  The overlay is
 * created hidden and reused; opening it rebuilds the rows. */
TrackInfoSheet *track_info_create(lv_obj_t *parent, const UiFonts *fonts,
                                  const TrackInfoHooks *hooks);

/* Snapshot `t` into the sheet and slide it up.  No-op when `t` is NULL or the
 * player has no track loaded. */
void track_info_open(TrackInfoSheet *s, const MfTrackInfo *t);

/* Slide back down (or hide immediately on the host/debug build).  Safe to call
 * when already closed. */
void track_info_close(TrackInfoSheet *s);

int track_info_is_open(const TrackInfoSheet *s);

/* 1 while the slide animation or a finger/scroll is active.  The sheet is
 * static otherwise; the app loop parks LVGL at 1 s instead of repainting the
 * whole screen at 60 fps. */
int track_info_wants_fast_refresh(const TrackInfoSheet *s);

void track_info_destroy(TrackInfoSheet *s);

#endif /* PLAYER_PAGE_TRACKINFO_H */
