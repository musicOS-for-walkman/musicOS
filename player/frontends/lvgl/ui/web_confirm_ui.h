/* web_confirm_ui.h - global device confirmation modal for musicos-webd (ADR-0103).
 *
 * Triggered by `web.confirm` RPC events when high_security is enabled and a
 * paired browser approves an Agent pairing request or mints a manual token.
 * Renders over any active page without interrupting audio playback.
 */
#ifndef PLAYER_WEB_CONFIRM_UI_H
#define PLAYER_WEB_CONFIRM_UI_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct WebConfirmUI WebConfirmUI;

typedef void (*WebConfirmDecideFn)(void *ctx, const char *confirm_id,
                                   int approved);

WebConfirmUI *web_confirm_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                                    WebConfirmDecideFn on_decide, void *ctx);
void web_confirm_ui_show(WebConfirmUI *w, const char *confirm_id,
                         const char *kind, const char *name,
                         const char *scopes, const char *code,
                         const char *source, int remaining_s);
void web_confirm_ui_update(WebConfirmUI *w, const char *confirm_id,
                           int remaining_s);
void web_confirm_ui_hide(WebConfirmUI *w);
int web_confirm_ui_is_open(const WebConfirmUI *w);
void web_confirm_ui_destroy(WebConfirmUI *w);

#endif /* PLAYER_WEB_CONFIRM_UI_H */
