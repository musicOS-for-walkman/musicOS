/* ui_transport.h - the five playback buttons: queue, previous, play, next and
 * play mode.  The player, and the controls of the visualizer. */
#ifndef PLAYER_UI_TRANSPORT_H
#define PLAYER_UI_TRANSPORT_H

#include "lvgl/lvgl.h"

#define UI_TRANSPORT_H 96
#define UI_TRANSPORT_W (UI_SCREEN_W - 28)

/* Keep it alive as long as the buttons. */
typedef struct {
    void (*on_list)(void *ctx);
    void (*on_prev)(void *ctx);
    void (*on_toggle)(void *ctx);
    void (*on_next)(void *ctx);
    void (*on_mode)(void *ctx);
    void *ctx;
} UiTransportHooks;

typedef struct {
    lv_obj_t *row;
    lv_obj_t *play_icon;
    lv_obj_t *mode_icon;
    lv_obj_t *mode_badge;
} UiTransport;

/* `w` is shared out between the buttons. */
void ui_transport(UiTransport *out, lv_obj_t *parent, int x, int y, int w,
                  const UiTransportHooks *hooks);
void ui_transport_set_playing(UiTransport *t, int playing);
/* 0 stop after this song, 1 in order, 2 shuffle, 3 repeat one. */
void ui_transport_set_mode(UiTransport *t, int play_mode);

#endif /* PLAYER_UI_TRANSPORT_H */
