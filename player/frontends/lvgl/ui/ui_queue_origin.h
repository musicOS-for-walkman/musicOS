/* ui_queue_origin.h - frontend view of temporary-queue origin data.
 *
 * The queue owns and persists the descriptor in core/; the frontend only
 * builds the same protocol fields (MfQueueOrigin) and hands them to
 * mf_cmd_queue_set_*() (ADR-0100 A13: no frontend core/ includes).  The
 * numeric kind values match core/queue_origin.h and are frozen here under
 * frontend-local names so both headers may coexist in in-process builds.
 */
#ifndef PLAYER_UI_QUEUE_ORIGIN_H
#define PLAYER_UI_QUEUE_ORIGIN_H

#include "musicos_frontend/mf_commands.h"

typedef MfQueueOrigin UiQueueOrigin;
typedef int UiQueueOriginKind;

enum {
    UI_QUEUE_ORIGIN_NONE = 0,
    UI_QUEUE_ORIGIN_LIB_TRACKS,
    UI_QUEUE_ORIGIN_LIB_ALBUM,
    UI_QUEUE_ORIGIN_LIB_ARTIST,
    UI_QUEUE_ORIGIN_LIB_HIRES_TRACKS,
    UI_QUEUE_ORIGIN_LIB_HIRES_ALBUM,
    UI_QUEUE_ORIGIN_LIB_HIRES_ARTIST,
    UI_QUEUE_ORIGIN_FILES_DIR,
    UI_QUEUE_ORIGIN_M3U
};

#endif /* PLAYER_UI_QUEUE_ORIGIN_H */
