// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_app.h - shared state, 245-PPI layout geometry, and theme palette for
 * musicos-ui-classic (ADR-0105 / docs/ipod-frontend.md). */
#ifndef MUSICOS_CLASSIC_APP_H
#define MUSICOS_CLASSIC_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf.h"

#define CLASSIC_PANEL_W 480

/* Concentric rounded-rect black bezel (corner arc centers = the 4 sharp
 * corners of the LCD viewport, uniform 12 px bezel thickness all around). */
#define CLASSIC_BEZEL_R 12
#define CLASSIC_BEZEL_X 6
#define CLASSIC_BEZEL_Y 8
#define CLASSIC_LCD_X   (CLASSIC_BEZEL_X + CLASSIC_BEZEL_R)
#define CLASSIC_LCD_Y   (CLASSIC_BEZEL_Y + CLASSIC_BEZEL_R)
#define CLASSIC_LCD_W   444
#define CLASSIC_LCD_H   368
#define CLASSIC_BEZEL_W (CLASSIC_LCD_W + CLASSIC_BEZEL_R * 2)
#define CLASSIC_BEZEL_H (CLASSIC_LCD_H + CLASSIC_BEZEL_R * 2)
#define CLASSIC_BAR_H   42
#define CLASSIC_BODY_Y  (CLASSIC_LCD_Y + CLASSIC_BAR_H)
#define CLASSIC_BODY_H  (CLASSIC_LCD_H - CLASSIC_BAR_H)

typedef enum ClassicTheme {
    CLASSIC_THEME_SILVER = 0,
    CLASSIC_THEME_BLACK  = 1
} ClassicTheme;

typedef enum ClassicScreenKind {
    SCR_MAIN = 0,          /* Split main menu + cover showcase */
    SCR_MUSIC,             /* Sub-menu: Cover Flow/Playlists/Artists/Albums/Songs/Folders/Queue */
    SCR_COVERFLOW,         /* GLES2 3D perspective album Cover Flow + flip tracklist */
    SCR_PLAYLISTS,         /* m3u playlist list */
    SCR_PLAYLIST_TRACKS,   /* Tracks inside one m3u (unified per-track detail) */
    SCR_ARTISTS,           /* Aggregated multi-artist list */
    SCR_ARTIST_ALBUMS,     /* Albums by selected artist (+ All Songs) */
    SCR_ALBUMS,            /* All albums list */
    SCR_ALBUM_TRACKS,      /* Tracks inside one album */
    SCR_SONGS,             /* All visible library tracks */
    SCR_FOLDERS,           /* Directory tree browser (respects ignored dirs) */
    SCR_QUEUE,             /* Current playback queue rows */
    SCR_NOW_PLAYING,       /* Now Playing screen */
    SCR_SETTINGS           /* Minimal listening settings + Switch to musicOS */
} ClassicScreenKind;

typedef enum ClassicNpBarMode {
    NP_BAR_PROGRESS = 0,   /* Normal elapsed/remaining bar */
    NP_BAR_VOLUME   = 1,   /* Volume 0..120 bar (wheel adjusts volume) */
    NP_BAR_SCRUB    = 2,   /* Scrub diamond bar (wheel seeks) */
    NP_BAR_INFO     = 3    /* Technical specs + BS.1770 loudness card */
} ClassicNpBarMode;

typedef enum ClassicWheelZone {
    WHEEL_NONE   = 0,
    WHEEL_CENTER = 1,
    WHEEL_MENU   = 2,
    WHEEL_PLAY   = 3,
    WHEEL_PREV   = 4,
    WHEEL_NEXT   = 5,
    WHEEL_RING   = 6
} ClassicWheelZone;

#define CLASSIC_STACK_MAX 8

typedef struct ClassicNavFrame {
    ClassicScreenKind kind;
    int               sel;          /* Selected row index */
    int               scroll;       /* Top visible row index */
    char              title[96];
    char              arg[512];     /* Artist name, album name, playlist path, or dir */
    char              arg2[160];    /* Optional artist qualifier for album */
} ClassicNavFrame;

typedef struct ClassicLayout {
    int panel_w;
    int panel_h;
    int wheel_cx;
    int wheel_cy;
    int wheel_r_out;
    int wheel_r_in;
    int center_r;
} ClassicLayout;

struct ClassicLib;
struct ClassicArt;
struct ClassicFont;
struct ClassicGpu;

typedef struct ClassicApp {
    MfClient           *mf;
    ClassicLayout       layout;
    ClassicTheme        theme;
    bool                body_dirty;       /* Re-bake metallic body + wheel tex */
    bool                dirty;            /* Re-rasterize LCD texture */
    bool                wheel_dirty;      /* GPU redraw for wheel press/glow */
    bool                lcd_swap_pending; /* Flip GPU double-buffered LCD tex */
    bool                screen_off;
    bool                swallow_tap;
    bool                quit;

    /* Navigation stack */
    ClassicNavFrame     stack[CLASSIC_STACK_MAX];
    int                 depth;

    /* GPU slide animation between menu frames (dir: +1 push, -1 pop, 0 idle) */
    int                 anim_dir;
    uint32_t            anim_start_ms;

    /* Now Playing interactive bar state */
    ClassicNpBarMode    np_mode;
    ClassicNpBarMode    np_return_mode;
    uint32_t            np_vol_until_ms;
    int64_t             scrub_ms;
    bool                scrub_active;
    uint32_t            scrub_last_ms;

    /* Wheel visual feedback (rendered on GPU) */
    ClassicWheelZone    pressed_zone;
    float               wheel_glow_angle;
    uint32_t            wheel_glow_until_ms;

    /* Fast-scroll initial letter badge */
    char                fast_badge[8];
    uint32_t            fast_badge_until_ms;

    /* Showcase cover Ken Burns slideshow on main menu */
    int                 showcase_idx;
    int                 showcase_prev_idx;
    uint32_t            showcase_start_ms;
    uint32_t            showcase_next_ms;

    /* Cover Flow 3D animation & flip-card state */
    float               cf_pos;
    int                 cf_target;
    bool                cf_flipped;
    float               cf_flip_t;
    int                 cf_track_sel;
    int                 cf_track_scroll;
    uint32_t            cf_last_ms;
    bool                cf_card_dirty;

    /* Power dialog modal */
    bool                power_dialog_open;
    int                 power_dialog_sel; /* 0=Power Off, 1=Reboot, 2=Cancel */

    /* Toast pill */
    char                toast[128];
    uint32_t            toast_until_ms;

    /* Subsystems */
    struct ClassicLib  *lib;
    struct ClassicArt  *art;
    struct ClassicFont *font;
    struct ClassicGpu  *gpu;
    uint32_t           *body_bg;        /* Panel_w * panel_h BGRA (upload once) */
    uint32_t           *lcd_buf;        /* CLASSIC_LCD_W * CLASSIC_LCD_H BGRA */
    uint32_t           *anim_prev_lcd;  /* SW fallback only when no GLES2 */
    uint32_t           *fb;             /* SW fallback only when no GLES2 */
} ClassicApp;

static inline ClassicNavFrame *classic_top(ClassicApp *app) {
    return &app->stack[app->depth > 0 ? app->depth - 1 : 0];
}

void classic_toast(ClassicApp *app, const char *msg, uint32_t now_ms,
                   uint32_t duration_ms);

#endif /* MUSICOS_CLASSIC_APP_H */
