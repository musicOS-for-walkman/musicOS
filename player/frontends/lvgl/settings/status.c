#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "shared/fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>

/* release / device information                                        */
/* ------------------------------------------------------------------ */

static int has_codec_token(const char *raw, const char *tok) {
    if (!raw || !tok || !tok[0]) return 0;
    size_t len = strlen(tok);
    const char *p = raw;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',') p++;
        if ((size_t)(p - start) == len && memcmp(start, tok, len) == 0)
            return 1;
    }
    return 0;
}

static int read_bt_addon_file(char *state, size_t state_cap,
                              char *codecs, size_t codecs_cap) {
    state[0] = 0;
    codecs[0] = 0;
    FILE *f = fopen("/run/musicos/bluealsa-addon.status", "re");
    if (!f) return -1;

    char line[192];
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        if (!strcmp(key, "state")) snprintf(state, state_cap, "%s", value);
        else if (!strcmp(key, "codecs")) snprintf(codecs, codecs_cap, "%s", value);
    }
    fclose(f);
    return 0;
}

void read_bt_addon_caps(SettingsBtAddonCaps *caps) {
    if (!caps) return;
    memset(caps, 0, sizeof(*caps));
    caps->has_ldac_enc = 1;

    char state[32], codecs[96];
    if (read_bt_addon_file(state, sizeof(state), codecs, sizeof(codecs)) == 0 &&
        codecs[0]) {
        caps->has_aac = has_codec_token(codecs, "aac");
        caps->has_aptx = has_codec_token(codecs, "aptx");
        caps->has_aptx_hd = has_codec_token(codecs, "aptx-hd");
        caps->has_ldac_enc = has_codec_token(codecs, "ldac-enc");
        caps->has_ldac_dec = has_codec_token(codecs, "ldac-dec");
    }
}

static void format_bt_addon_codecs(char *dst, size_t cap, const char *raw) {
    int has_sbc = has_codec_token(raw, "sbc");
    int has_aac = has_codec_token(raw, "aac");
    int has_aptx = has_codec_token(raw, "aptx");
    int has_aptx_hd = has_codec_token(raw, "aptx-hd");
    int has_enc = has_codec_token(raw, "ldac-enc");
    int has_dec = has_codec_token(raw, "ldac-dec");

    dst[0] = 0;
    size_t pos = 0;
    if (has_sbc)
        pos += (size_t)snprintf(dst + pos, cap - pos, "%sSBC", pos ? " · " : "");
    if (has_aac && pos < cap)
        pos += (size_t)snprintf(dst + pos, cap - pos, "%sAAC", pos ? " · " : "");
    if ((has_aptx || has_aptx_hd) && pos < cap) {
        const char *aptx_label = (has_aptx && has_aptx_hd) ? "aptX/HD"
                               : has_aptx_hd ? "aptX HD"
                                             : "aptX";
        pos += (size_t)snprintf(dst + pos, cap - pos, "%s%s", pos ? " · " : "",
                                aptx_label);
    }
    if ((has_enc || has_dec) && pos < cap) {
        const char *ldac_label = (has_enc && has_dec) ? "LDAC (TX/RX)"
                               : has_dec ? "LDAC (RX)"
                                         : "LDAC (TX)";
        pos += (size_t)snprintf(dst + pos, cap - pos, "%s%s", pos ? " · " : "",
                                ldac_label);
    }
    if (!dst[0] && raw[0])
        snprintf(dst, cap, "%s", raw);
}

static void read_bt_addon_status(SettingsAbout *a) {
    snprintf(a->bt_codecs, sizeof(a->bt_codecs), "%s",
             TR(STR_SET_ABOUT_BT_CODECS_BUILTIN));
    snprintf(a->bt_codecs_sub, sizeof(a->bt_codecs_sub), "%s",
             TR(STR_SET_ABOUT_BT_CODECS_BUILTIN_SUB));

    char state[32], codecs[96];
    if (read_bt_addon_file(state, sizeof(state), codecs, sizeof(codecs)) != 0)
        return;

    if (!strcmp(state, "active")) {
        snprintf(a->bt_codecs, sizeof(a->bt_codecs), "%s",
                 TR(STR_SET_ABOUT_BT_CODECS_ADDON));
        if (codecs[0])
            format_bt_addon_codecs(a->bt_codecs_sub, sizeof(a->bt_codecs_sub), codecs);
    } else if (!strcmp(state, "fallback")) {
        snprintf(a->bt_codecs, sizeof(a->bt_codecs), "%s",
                 TR(STR_SET_ABOUT_BT_CODECS_FALLBACK));
        snprintf(a->bt_codecs_sub, sizeof(a->bt_codecs_sub), "%s",
                 TR(STR_SET_ABOUT_BT_CODECS_FALLBACK_SUB));
    } else if (codecs[0] && strcmp(codecs, "sbc ldac-enc") != 0) {
        format_bt_addon_codecs(a->bt_codecs_sub, sizeof(a->bt_codecs_sub), codecs);
    }
}

void read_release(SettingsAbout *a) {
    SettingsNvpInfo nvp;
    nvp_read_info(&nvp);
    const char *unk = TR(STR_UNKNOWN);

    snprintf(a->version, sizeof(a->version), "musicOS 0.1");
    snprintf(a->version_sub, sizeof(a->version_sub), "%s", TR(STR_SET_ABOUT_BUILD_NA));
    snprintf(a->model, sizeof(a->model), "%s", unk);
    snprintf(a->model_sub, sizeof(a->model_sub), "MT8590");
    snprintf(a->serial, sizeof(a->serial), "%s", unk);
    snprintf(a->serial_source, sizeof(a->serial_source), "%s", TR(STR_SET_ABOUT_SERIAL_CMDLINE));
    snprintf(a->kernel, sizeof(a->kernel), "%s", unk);
    snprintf(a->kernel_sub, sizeof(a->kernel_sub), "");
    snprintf(a->region, sizeof(a->region), "%s",
             strcmp(nvp.region, unk) ? nvp.region : unk);

    char name[48] = "musicOS";
    char board[80] = "";
    char buildroot[48] = "";
    char git[48] = "";

    FILE *f = fopen("/etc/musicos-release", "re");
    if (f) {
        char line[192];
        while (fgets(line, sizeof(line), f)) {
            char *key = NULL, *value = NULL;
            if (fsutil_split_kv(line, &key, &value) != 0) continue;
            const char *k = key;
            const char *v = value;
            if (!strcmp(k, "name")) snprintf(name, sizeof(name), "%s", v);
            else if (!strcmp(k, "board")) snprintf(board, sizeof(board), "%s", v);
            else if (!strcmp(k, "buildroot")) snprintf(buildroot, sizeof(buildroot), "%s", v);
            else if (!strcmp(k, "git")) snprintf(git, sizeof(git), "%s", v);
        }
        fclose(f);

        snprintf(a->version, sizeof(a->version), "%s 0.1", name);
        if (buildroot[0] && git[0])
            snprintf(a->version_sub, sizeof(a->version_sub),
                     "Buildroot %s · %s", buildroot, git);
        else if (buildroot[0])
            snprintf(a->version_sub, sizeof(a->version_sub),
                     "Buildroot %s", buildroot);
        else if (git[0])
            snprintf(a->version_sub, sizeof(a->version_sub), "git %s", git);

        if (board[0]) {
            const char *par = strstr(board, " (");
            if (par) {
                size_t n = (size_t)(par - board);
                if (n >= sizeof(a->model)) n = sizeof(a->model) - 1;
                memcpy(a->model, board, n);
                a->model[n] = 0;
                const char *open = strchr(board, '(');
                const char *close = strchr(board, ')');
                if (open && close && close > open + 1) {
                    size_t m = (size_t)(close - open - 1);
                    if (m >= sizeof(a->model_sub)) m = sizeof(a->model_sub) - 1;
                    memcpy(a->model_sub, open + 1, m);
                    a->model_sub[m] = 0;
                }
            } else {
                snprintf(a->model, sizeof(a->model), "%s", board);
                a->model_sub[0] = 0;
            }
        }
    }

    /* Prefer the release board, but fall back to what NVP records.  This is
     * only a label; the diagnostic page shows the raw NVP values separately. */
    if (!strcmp(a->model, unk)) {
        if (strcmp(nvp.model_name, unk))
            snprintf(a->model, sizeof(a->model), "%s", nvp.model_name);
        else if (strcmp(nvp.product, unk))
            snprintf(a->model, sizeof(a->model), "%s", nvp.product);
    }

    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(a->kernel, sizeof(a->kernel), "%s", u.release);
        snprintf(a->kernel_sub, sizeof(a->kernel_sub), "%s", u.machine);
    }

    f = fopen("/proc/cmdline", "re");
    if (f) {
        char cmd[1024];
        if (fgets(cmd, sizeof(cmd), f)) {
            const char *p = strstr(cmd, "androidboot.serialno=");
            if (p) {
                p += strlen("androidboot.serialno=");
                size_t n = 0;
                while (p[n] && p[n] != ' ' && p[n] != '\n' && p[n] != '\r' &&
                       n + 1 < sizeof(a->serial)) {
                    a->serial[n] = p[n];
                    n++;
                }
                a->serial[n] = 0;
                if (a->serial[0]) {
                    snprintf(a->serial_source, sizeof(a->serial_source), "%s",
                             TR(STR_SET_ABOUT_SERIAL_CMDLINE));
                } else {
                    snprintf(a->serial, sizeof(a->serial), "%s", unk);
                }
            }
        }
        fclose(f);
    }

    if (!strcmp(a->serial, unk) && strcmp(nvp.serial, unk)) {
        snprintf(a->serial, sizeof(a->serial), "%s", nvp.serial);
        snprintf(a->serial_source, sizeof(a->serial_source), "%s",
                 TR(STR_SET_ABOUT_SERIAL_NVP));
    }

    read_bt_addon_status(a);
}

/* Format "used / total" for the storage rows.  Decimal units match how
 * storage is marketed: 12.4 GB, not 11.5 GiB. */
void format_usage(char *buf, size_t cap, unsigned long long used,
                  unsigned long long total) {
    if (!buf || cap == 0) return;
    if (total == 0) {
        snprintf(buf, cap, "%s", TR(STR_SET_NA));
        return;
    }
    if (total >= 1000000000ULL)
        snprintf(buf, cap, "%.1f / %.1f GB",
                 (double)used / 1000000000.0, (double)total / 1000000000.0);
    else
        snprintf(buf, cap, "%.0f / %.0f MB",
                 (double)used / 1000000.0, (double)total / 1000000.0);
}

/* ------------------------------------------------------------------ */

/* live status                                                         */
/* ------------------------------------------------------------------ */

/* Pages that render Bluetooth state out of SettingsUI.bt.  All of them must
 * re-read the snapshot on tick: click handlers also set "initializing" and
 * "scanning" optimistically, so a page that never reloads keeps those values
 * forever.  That is how the A2DP Source page ended up sitting on
 * "正在初始化蓝牙后端…" while the backend was long since up. */
int settings_touch_down(void) {
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        if (lv_indev_get_state(i) == LV_INDEV_STATE_PRESSED) return 1;
    return 0;
}

void settings_ui_radio_changed(SettingsUI *s) {
    if (!s || !s->visible || ui_transition_busy()) return;
    if (!page_shows_bt(s->page) && s->page != PAGE_WIFI && s->page != PAGE_WEB)
        return;
    /* bt_power_pending counts seconds; this call is not one of them. */
    if (s->bt_power_pending > 0) s->bt_power_pending++;
    settings_ui_tick(s);
}

int page_shows_bt(SettingsPage page) {
    const SettingsPageDef *def = settings_page_def(page);
    return def && (def->flags & SETTINGS_PAGE_BT);
}

void load_status(SettingsUI *s) {
    memset(&s->status, 0, sizeof(s->status));
    snprintf(s->status.db_path, sizeof(s->status.db_path), "%s", music_db_path());
    if (s->hooks.get_status) s->hooks.get_status(s->hooks.ctx, &s->status);
    if (page_shows_bt(s->page) || s->page == PAGE_CONNECTIVITY ||
        s->page == PAGE_ROOT) {
        memset(&s->bt, 0, sizeof(s->bt));
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
#if defined(MUSICOS_HOST) && !defined(MUSICOS_SIM)
        /* Plain desktop build: no BlueZ, draw a chosen preview state instead.
         * The sim profile has a real (virtual) backend, so it uses the live
         * snapshot just like the device. */
        if (s->bt_preview) bt_preview_status(s, &s->bt);
#endif
    }
    if (s->page == PAGE_ROOT || s->page == PAGE_CONNECTIVITY ||
        s->page == PAGE_WIFI ||
        s->page == PAGE_AIRPLAY || s->page == PAGE_WEB ||
        s->page == PAGE_ADVANCED) {
        memset(&s->wifi, 0, sizeof(s->wifi));
        if (s->hooks.get_wifi) s->hooks.get_wifi(s->hooks.ctx, &s->wifi);
    }
    if (s->page == PAGE_AIRPLAY) {
        memset(&s->airplay, 0, sizeof(s->airplay));
        if (s->hooks.get_airplay) s->hooks.get_airplay(s->hooks.ctx, &s->airplay);
    }
    if (s->page == PAGE_WEB) {
        memset(&s->web, 0, sizeof(s->web));
        if (s->hooks.get_web) s->hooks.get_web(s->hooks.ctx, &s->web);
    }
    if (s->page == PAGE_REGION || s->page == PAGE_REGION_TZ ||
        s->page == PAGE_REGION_TIME) {
        memset(&s->region, 0, sizeof(s->region));
        if (s->hooks.get_region) s->hooks.get_region(s->hooks.ctx, &s->region);
    }
    if (s->page == PAGE_OPT_STORAGE && s->hooks.get_opt_usage) {
        memset(&s->opt_usage, 0, sizeof(s->opt_usage));
        s->hooks.get_opt_usage(s->hooks.ctx, &s->opt_usage);
    }
    if (s->ums_preview) {
        s->status.usb_present = 1;
        s->status.sd_present = 1;
        s->status.ums_supported = 1;
        s->status.ums_active = 1;
    }
    load_power(s);
}

void refresh_status(SettingsUI *s) {
    /* Each page updates its own widgets; the registry decides which refresh
     * runs, so this stays a single lookup instead of a growing switch. */
    const SettingsPageDef *def = s ? settings_page_def(s->page) : NULL;
    if (def && def->refresh) def->refresh(s);
}
