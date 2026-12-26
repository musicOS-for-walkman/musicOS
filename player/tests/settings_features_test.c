/* settings_features_test.c - unit + SDK/RPC integration tests for:
 *   1. audio/channel_dsp.h (mono fold-down & balance attenuation, no-clip)
 *   2. audio/audio_settings.c (balance & mono persistence in audio.conf)
 *   3. bt/prefs.c (auto_off_s, codec, ldac_quality persistence & idle timer)
 *   4. shared/region_config.c (timezone validation, save/load, TZ/clock_24h)
 *   5. End-to-end in-process RpcServer + libmusicos_frontend.a:
 *      - settings.set sound.balance / sound.mono
 *      - bt.set_auto_off / bt.set_codec / bt.get
 *      - region.get / region.set / region.set_time / region.ntp_sync
 *      - library.rebuild
 */
#define _GNU_SOURCE
#include "musicos_frontend/mf.h"
#include "platform/inproc/inproc_bridge.h"

#include "daemon/audio/audio_settings.h"
#include "daemon/audio/channel_dsp.h"
#include "daemon/bt/backend.h"
#include "daemon/bt/prefs.h"
#include "daemon/core/player.h"
#include "daemon/core/settings.h"
#include "daemon/library/library.h"
#include "daemon/rpc/rpc_internal.h"
#include "shared/pathcfg.h"
#include "shared/i18n.h"
#include "shared/region_config.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_failures;
#define CHECK(c) do { \
    if (!(c)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        g_failures++; \
    } \
} while (0)

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void test_channel_dsp(void) {
    /* Center / stereo: untouched */
    int32_t s32[4] = { 1000000, -2000000, INT32_MAX, INT32_MIN };
    audio_channel_process_s32(s32, 2, 2, 0, 0);
    CHECK(s32[0] == 1000000 && s32[1] == -2000000);
    CHECK(s32[2] == INT32_MAX && s32[3] == INT32_MIN);

    /* Mono fold-down (L+R)/2 without overflow at extremes */
    int32_t m32[6] = { 1000, -1000, INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN };
    audio_channel_process_s32(m32, 3, 2, 1, 0);
    CHECK(m32[0] == 0 && m32[1] == 0);
    CHECK(m32[2] == INT32_MAX && m32[3] == INT32_MAX);
    CHECK(m32[4] == INT32_MIN && m32[5] == INT32_MIN);

    /* Balance left (-10 -> right muted, -5 -> right halved) */
    int32_t bl[2] = { 1000, 1000 };
    audio_channel_process_s32(bl, 1, 2, 0, -10);
    CHECK(bl[0] == 1000 && bl[1] == 0);
    bl[0] = 1000; bl[1] = 1000;
    audio_channel_process_s32(bl, 1, 2, 0, -5);
    CHECK(bl[0] == 1000 && bl[1] == 500);

    /* Balance right (+10 -> left muted, +5 -> left halved) */
    int32_t br[2] = { 1000, 1000 };
    audio_channel_process_s32(br, 1, 2, 0, +10);
    CHECK(br[0] == 0 && br[1] == 1000);
    br[0] = 1000; br[1] = 1000;
    audio_channel_process_s32(br, 1, 2, 0, +5);
    CHECK(br[0] == 500 && br[1] == 1000);

    /* Combined mono + balance (+5): mono 600 then L=300, R=600 */
    int32_t mb[2] = { 1000, 200 };
    audio_channel_process_s32(mb, 1, 2, 1, +5);
    CHECK(mb[0] == 300 && mb[1] == 600);

    /* S16 mono + extremes + balance */
    int16_t s16[6] = { 2000, 0, INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN };
    audio_channel_process_s16(s16, 3, 2, 1, -5);
    CHECK(s16[0] == 1000 && s16[1] == 500);
    CHECK(s16[2] == INT16_MAX && s16[3] == (int16_t)(((int32_t)INT16_MAX * 5) / 10));
    CHECK(s16[4] == INT16_MIN && s16[5] == (int16_t)(((int32_t)INT16_MIN * 5) / 10));
}

static void test_bt_prefs_and_timer(void) {
    CHECK(bt_prefs_set_auto_off(600) == 0);
    CHECK(bt_prefs_auto_off() == 600);
    CHECK(bt_prefs_set_auto_off(300) != 0);
    CHECK(bt_prefs_set_auto_off(-1) != 0);

    CHECK(bt_prefs_set_codec("LDAC") == 0);
    CHECK(strcmp(bt_prefs_codec(), "LDAC") == 0);
    CHECK(bt_prefs_set_codec("BOGUS") != 0);
    CHECK(strcmp(bt_prefs_codec(), "LDAC") == 0);

    CHECK(bt_prefs_set_ldac_quality("hq") == 0);
    CHECK(strcmp(bt_prefs_ldac_quality(), "hq") == 0);
    CHECK(bt_prefs_set_ldac_quality("ultra") != 0);
    CHECK(strcmp(bt_prefs_ldac_quality(), "hq") == 0);

    /* Idle auto-off state machine */
    bt_prefs_auto_off_reset();
    CHECK(bt_prefs_auto_off_tick(1, 0, 1000) == 0);
    CHECK(bt_prefs_auto_off_tick(1, 0, 1000 + 599000) == 0);
    /* Busy resets the timer */
    CHECK(bt_prefs_auto_off_tick(1, 1, 1000 + 599500) == 0);
    CHECK(bt_prefs_auto_off_tick(1, 0, 1000 + 600000) == 0);
    CHECK(bt_prefs_auto_off_tick(1, 0, 1000 + 600000 + 600000) == 1);
    /* Fires once per idle window until armed again */
    CHECK(bt_prefs_auto_off_tick(1, 0, 1000 + 600000 + 601000) == 0);
    /* Disabled never fires */
    CHECK(bt_prefs_set_auto_off(0) == 0);
    CHECK(bt_prefs_auto_off_tick(1, 0, 9999999) == 0);
}

static void test_region_config(const char *dir) {
    CHECK(region_config_tz_valid("Asia/Shanghai") == 1);
    CHECK(region_config_tz_valid("UTC") == 1);
    CHECK(region_config_tz_valid("America/New_York") == 1);
    CHECK(region_config_tz_valid("") == 0);
    CHECK(region_config_tz_valid("/etc/passwd") == 0);
    CHECK(region_config_tz_valid("../Asia/Tokyo") == 0);
    CHECK(region_config_tz_valid("Asia/Tokyo;id") == 0);

    char path[320];
    snprintf(path, sizeof(path), "%s/test-region.conf", dir);
    RegionConfig w;
    region_config_defaults(&w);
    CHECK(strcmp(w.locale, "en_US") == 0);
    snprintf(w.timezone, sizeof(w.timezone), "%s", "Asia/Tokyo");
    snprintf(w.locale, sizeof(w.locale), "%s", "zh_CN");
    w.clock_24h = 0;
    w.ntp_auto = 0;
    CHECK(region_config_save(path, &w) == 0);

    RegionConfig r;
    region_config_defaults(&r);
    CHECK(region_config_load(path, &r) == 0);
    CHECK(strcmp(r.timezone, "Asia/Tokyo") == 0);
    CHECK(strcmp(r.locale, "zh_CN") == 0);
    CHECK(r.clock_24h == 0);
    CHECK(r.ntp_auto == 0);

    /* i18n runtime + @i18n: token expansion */
    i18n_init_from_env(NULL, NULL);
    CHECK(i18n_lang() == I18N_LANG_EN_US);
    I18nLang parsed = I18N_LANG_EN_US;
    CHECK(i18n_parse_lang("zh-CN", &parsed) == 0 && parsed == I18N_LANG_ZH_CN);
    CHECK(i18n_parse_lang("en_US", &parsed) == 0 && parsed == I18N_LANG_EN_US);
    CHECK(i18n_parse_lang("fr_FR", &parsed) != 0);
    char loc[128];
    i18n_set_lang(I18N_LANG_ZH_CN);
    CHECK(strcmp(TR(STR_OK), "确定") == 0);
    CHECK(strcmp(i18n_localize("@i18n:NTP_TIMEOUT", loc, sizeof(loc)),
                 "NTP 对时超时，请检查网络") == 0);
    CHECK(strcmp(i18n_localize("@i18n:EQ_NOT_SAVED|@i18n:EQ_WRITE_ERR",
                               loc, sizeof(loc)),
                 "写入 tct_sg 失败；配置未保存") == 0);
    i18n_set_lang(I18N_LANG_EN_US);
    CHECK(strcmp(TR(STR_OK), "OK") == 0);
    CHECK(strcmp(i18n_localize("@i18n:NTP_TIMEOUT", loc, sizeof(loc)),
                 "NTP sync timed out; check network") == 0);
    CHECK(strcmp(i18n_localize("@i18n:UAC_OUT_OPEN|hw:0,0|busy",
                               loc, sizeof(loc)),
                 "Output hw:0,0 open failed: busy") == 0);
    CHECK(strcmp(i18n_localize("@i18n:EQ_NOT_SAVED|@i18n:EQ_WRITE_ERR",
                               loc, sizeof(loc)),
                 "Failed to write tct_sg; config not saved") == 0);
    CHECK(strcmp(i18n_localize("plain text", loc, sizeof(loc)),
                 "plain text") == 0);

    region_config_set_active(&r);
    CHECK(region_config_clock_24h() == 0);
    region_config_apply_tz(r.timezone);
    const char *env_tz = getenv("TZ");
    CHECK(env_tz && strcmp(env_tz, "Asia/Tokyo") == 0);
}

static void pump_until_online(MfClient *mf, int max_ms) {
    for (int t = 0; t < max_ms; t += 10) {
        (void)mf_tick(mf);
        if (mf_sync_state(mf) == MF_SYNC_ONLINE) return;
        sleep_ms(10);
    }
}

static MfOpState wait_op(MfClient *mf, MfOpId op, int max_ms) {
    for (int t = 0; t < max_ms; t += 10) {
        (void)mf_tick(mf);
        MfOpState st = mf_op_state(mf, op);
        if (st != MF_OP_PENDING && st != MF_OP_UNKNOWN) return st;
        sleep_ms(10);
    }
    return mf_op_state(mf, op);
}

static int find_setting_value(const MfClient *mf, const char *key, int *out) {
    const MfSettingsSchema *sc = mf_settings_schema(mf);
    if (!sc || !sc->present) return 0;
    for (int i = 0; i < sc->count; i++) {
        if (!strcmp(sc->items[i].key, key)) {
            *out = sc->items[i].value;
            return 1;
        }
    }
    return 0;
}

static void test_rpc_and_sdk(void) {
    PlayerCore core;
    player_core_init(&core);
    core_settings_register_defaults(&core);
    rpc_region_init();
    library_init(music_db_path());
    (void)bt_backend_start();

    RpcServer *srv = NULL;
    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "settings-features-test";
    cfg.role = MF_ROLE_PRIMARY;
    MusicosInprocBridge *bridge =
        musicos_inproc_bridge_open(&core, &srv, &cfg.transport);
    CHECK(bridge != NULL && srv != NULL);
    if (!bridge) return;

    MfErrorInfo err;
    MfClient *mf = mf_open(&cfg, &err);
    CHECK(mf != NULL);
    if (!mf) {
        musicos_inproc_bridge_close(bridge);
        return;
    }

    pump_until_online(mf, 2000);
    CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);

    /* 1. sound.balance & sound.mono in settings.schema + settings.set */
    int val = 99;
    CHECK(find_setting_value(mf, "sound.balance", &val) && val == 0);
    CHECK(find_setting_value(mf, "sound.mono", &val) && val == 0);

    MfOpId op = 0;
    CHECK(mf_cmd_settings_set(mf, "sound.balance", -6, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    CHECK(audio_settings_balance() == -6);

    op = 0;
    CHECK(mf_cmd_settings_set(mf, "sound.mono", 1, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    CHECK(audio_settings_mono() == 1);

    /* Out-of-range balance rejected */
    op = 0;
    CHECK(mf_cmd_settings_set(mf, "sound.balance", 42, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    /* 2. BT auto_off & codec RPCs + bt.get fields */
    op = 0;
    CHECK(mf_cmd_bt_set_auto_off(mf, 600, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    CHECK(mf_view(mf)->bt.auto_off_s == 600);
    CHECK(bt_prefs_auto_off() == 600);

    op = 0;
    CHECK(mf_cmd_bt_set_codec(mf, "AAC", "sq", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    CHECK(strcmp(mf_view(mf)->bt.preferred_codec, "AAC") == 0);
    CHECK(strcmp(mf_view(mf)->bt.ldac_quality, "sq") == 0);
    CHECK(strcmp(bt_prefs_codec(), "AAC") == 0);
    CHECK(strcmp(bt_prefs_ldac_quality(), "sq") == 0);

    /* 3. Region RPCs: region.get, region.set, region.set_time, region.ntp_sync */
    CHECK(mf_view(mf)->region.present);
    op = 0;
    CHECK(mf_cmd_region_set(mf, "Europe/London", 0, 0, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    CHECK(strcmp(mf_view(mf)->region.timezone, "Europe/London") == 0);
    CHECK(!mf_view(mf)->region.clock_24h);
    CHECK(!mf_view(mf)->region.ntp_auto);

    /* Locale switch via region.set */
    op = 0;
    CHECK(mf_cmd_region_set_locale(mf, "en_US", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    CHECK(strcmp(mf_view(mf)->region.locale, "en_US") == 0);

    /* Invalid locale rejected */
    op = 0;
    CHECK(mf_cmd_region_set_locale(mf, "xx_YY", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    /* Invalid timezone rejected */
    op = 0;
    CHECK(mf_cmd_region_set(mf, "../bad", -1, -1, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    /* Host refuses to step system clock */
    op = 0;
    CHECK(mf_cmd_region_set_time(mf, 1735000000LL, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    /* NTP sync succeeds cleanly on host */
    op = 0;
    CHECK(mf_cmd_region_ntp_sync(mf, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    for (int i = 0; i < 200; i++) {
        (void)mf_tick(mf);
        if (mf_view(mf)->region.ntp_last_ok > 0 && !mf_view(mf)->region.ntp_syncing)
            break;
        sleep_ms(20);
    }
    CHECK(mf_view(mf)->region.ntp_last_ok > 0);
    CHECK(!mf_view(mf)->region.ntp_syncing);

    /* 4. library.rebuild RPC */
    op = 0;
    CHECK(mf_cmd_library_rebuild(mf, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);

    mf_close(mf);
    musicos_inproc_bridge_close(bridge);
    bt_backend_shutdown();
}

int main(void) {
    char dir[] = "/tmp/musicos-settings-feat-XXXXXX";
    if (!mkdtemp(dir)) {
        printf("FAIL cannot create temp dir\n");
        return 1;
    }
    setenv("XDG_DATA_HOME", dir, 1);

    test_channel_dsp();
    test_bt_prefs_and_timer();
    test_region_config(dir);
    test_rpc_and_sdk();

    if (g_failures == 0) {
        printf("settings_features_test: OK (channel_dsp + bt_prefs + region + sdk/rpc)\n");
        return 0;
    }
    printf("settings_features_test: FAILED (%d failure(s))\n", g_failures);
    return 1;
}
