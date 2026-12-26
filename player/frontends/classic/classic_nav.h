// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_nav.h - hierarchical menu navigation and input routing. */
#ifndef MUSICOS_CLASSIC_NAV_H
#define MUSICOS_CLASSIC_NAV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "classic_app.h"
#include "classic_wheel.h"

#define CLASSIC_LIST_ROW_H 54
#define CLASSIC_LIST_ROWS  6

void classic_nav_init(ClassicApp *app);
void classic_nav_goto(ClassicApp *app, ClassicScreenKind kind, uint32_t now_ms);
void classic_nav_push(ClassicApp *app, ClassicScreenKind kind,
                      const char *title, const char *arg, const char *arg2,
                      uint32_t now_ms);
const char *classic_nav_frame_title(const ClassicNavFrame *fr);
void classic_nav_clamp(ClassicApp *app);
void classic_nav_toast_err(ClassicApp *app, const char *what, MfError err,
                           uint32_t now_ms);

int  classic_nav_row_count(ClassicApp *app);
void classic_nav_row_info(ClassicApp *app, int row,
                          char *label, size_t lcap,
                          char *sub, size_t scap,
                          char *val, size_t vcap,
                          bool *chevron, bool *is_playing);
void classic_nav_activate_row(ClassicApp *app, uint32_t now_ms);
void classic_nav_play_cf_track(ClassicApp *app, uint32_t now_ms);

void classic_nav_handle_action(ClassicApp *app, const ClassicWheelAction *act,
                               uint32_t now_ms);
void classic_nav_handle_key(ClassicApp *app, uint32_t keycode, uint32_t now_ms);
void classic_nav_tick(ClassicApp *app, uint32_t now_ms);

/* Read a boolean setting from mf_settings_schema (returns false if absent). */
bool classic_nav_setting_bool(const MfClient *mf, const char *key);

#endif /* MUSICOS_CLASSIC_NAV_H */
