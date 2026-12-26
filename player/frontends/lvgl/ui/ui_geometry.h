/* ui_geometry.h - player aliases for the shared panel geometry.
 *
 * The actual values live in ../../panel_geometry.h so bootui and bootshow
 * (which do not link LVGL or the player) use the same panel profile.  Page
 * files should keep using UI_SCREEN_* / UI_CONTENT_H / UI_BODY_H; this header
 * only maps those names onto PANEL_*.
 */
#ifndef PLAYER_UI_GEOMETRY_H
#define PLAYER_UI_GEOMETRY_H

#include "../../../../panel_geometry.h"

#define UI_SCREEN_W PANEL_W
#define UI_SCREEN_H PANEL_H

#define UI_STATUS_H  PANEL_STATUS_H
#define UI_CONTENT_H PANEL_CONTENT_H
#define UI_HEADER_H  PANEL_HEADER_H
#define UI_BODY_H    PANEL_BODY_H

#define UI_FROM_BOTTOM(n) PANEL_FROM_BOTTOM(n)
#define UI_CENTER_Y(h)    PANEL_CENTER_Y(h)
#define UI_PANEL_EXTRA    PANEL_EXTRA_H

#endif /* PLAYER_UI_GEOMETRY_H */
