/* shared/i18n_ids.h - compile-time UiStrId enum expanded from domain catalogs. */
#ifndef PLAYER_SHARED_I18N_IDS_H
#define PLAYER_SHARED_I18N_IDS_H

typedef enum {
    STR_NONE = 0,
#define I18N_ENTRY(id, zh, en) id,
#define I18N_TOKEN(id, key, zh, en) id,
#include "shared/i18n/str_common.h"
#include "shared/i18n/str_home.h"
#include "shared/i18n/str_browser.h"
#include "shared/i18n/str_audio.h"
#include "shared/i18n/str_settings.h"
#include "shared/i18n/str_connectivity.h"
#include "shared/i18n/str_classic.h"
#include "shared/i18n/str_daemon.h"
#undef I18N_TOKEN
#undef I18N_ENTRY
    STR_COUNT
} UiStrId;

#endif /* PLAYER_SHARED_I18N_IDS_H */
