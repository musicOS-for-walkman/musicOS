/* dsp_host_test.c - end-to-end integration tests for musicosd DSP Host & Supervisor (RFC-0004).
 *
 * Uses SDL's disk driver (no sound card required) with musicos-dsp-reverb-host
 * and dsp_mock_provider to verify:
 *   1. Disabled/off passthrough (no child spawned, zero faults).
 *   2. musicos-dsp-reverb-host live processing + dsp.json persistence.
 *   3. 4x upsampling + fixed 512->2048 blocks + 32-bit promotion + exact output
 *      frame count across non-block-aligned same-spec gapless track switch.
 *   4. Per-effect unsupported format bypass (96 kHz bypasses 44.1/48k upsampler
 *      while keeping post active).
 *   5. Mid-stream crash (4x libswresample fallback: clean EOS, 0 output_error).
 *   6. Single hang -> 50 ms watchdog immediately invalidates session (verifies
 *      ZERO blocks sent to retired session_id & fresh session_id on recovery).
 *   7. Frozen-spec violation (bad out_frames) immediately invalidates session.
 *   8. needs_reopen on rate-changing set_config without mutating live session.
 *   9. Slow cold start (400 ms) does not block audio_start().
 *  10. Add-on manifest validation (standalone vs buildroot mismatch & symlink escape).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/audio/audio.h"
#include "daemon/dsp/dsp.h"
#include "shared/fsutil.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_pass = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void msleep(int ms) { usleep((useconds_t)ms * 1000u); }

static void write_wav_frames(const char *path, unsigned rate, uint32_t frames, double freq) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    uint32_t data_bytes = frames * 4u;
    uint32_t riff = 36u + data_bytes;
    uint32_t fmt = 16u;
    uint16_t pcm = 1u, ch = 2u, block = 4u, bits = 16u;
    uint32_t byte_rate = rate * 4u;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f); fwrite(&byte_rate, 4, 1, f);
    fwrite(&block, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    for (uint32_t i = 0; i < frames; i++) {
        int16_t v = (int16_t)(10000.0 * sin(2.0 * 3.14159265358979323846 * freq * (double)i / (double)rate));
        fwrite(&v, 2, 1, f); fwrite(&v, 2, 1, f);
    }
    fclose(f);
}

typedef struct {
    pthread_mutex_t mu;
    size_t total_frames;
    int last_rate;
    int64_t energy;
} TapCapture;

static void tap_reset(TapCapture *tc) {
    pthread_mutex_lock(&tc->mu);
    tc->total_frames = 0;
    tc->last_rate = 0;
    tc->energy = 0;
    pthread_mutex_unlock(&tc->mu);
}

static void tap_cb(void *ctx, const int16_t *pcm, int frames, int rate) {
    TapCapture *tc = (TapCapture *)ctx;
    pthread_mutex_lock(&tc->mu);
    tc->total_frames += (size_t)frames;
    tc->last_rate = rate;
    for (int i = 0; i < frames * 2; i++) tc->energy += llabs((long long)pcm[i]);
    pthread_mutex_unlock(&tc->mu);
}

static void write_manifest(const char *dir, const char *id, const char *name, const char *exec) {
    char p[512], doc[1024];
    snprintf(p, sizeof(p), "%s/%s.json", dir, id);
    snprintf(doc, sizeof(doc),
             "{\"id\":\"%s\",\"name\":\"%s\",\"version\":\"1.0.0\",\"exec\":\"%s\"}\n",
             id, name, exec);
    CHECK(fsutil_write_atomic(p, doc, strlen(doc)) == 0);
}

static int wait_dsp_state(DspRuntimeState want, int timeout_ms) {
    for (int i = 0; i < timeout_ms; i += 20) {
        DspSnapshot snap;
        dsp_get_snapshot(&snap);
        if (snap.state == want) return 0;
        msleep(20);
    }
    return -1;
}

static void wait_provider_ready(const char *id, int timeout_ms) {
    for (int i = 0; i < timeout_ms; i += 20) {
        DspSnapshot snap;
        dsp_get_snapshot(&snap);
        if (strcmp(snap.active_provider, id) == 0 &&
            (snap.state == DSP_STATE_IDLE || snap.state == DSP_STATE_ACTIVE))
            return;
        msleep(20);
    }
    fprintf(stderr, "timeout waiting for provider %s\n", id);
    exit(1);
}

static void wait_playback_done(int timeout_ms) {
    for (int i = 0; i < timeout_ms && audio_active(); i += 20) msleep(20);
    CHECK(!audio_active());
}

static void clear_mock_env(void) {
    unsetenv("DSP_MOCK_HANG_AFTER");
    unsetenv("DSP_MOCK_CRASH_AFTER");
    unsetenv("DSP_MOCK_BAD_FRAMES_AFTER");
    unsetenv("DSP_MOCK_SLOW_START_MS");
    unsetenv("DSP_MOCK_LOAD_US");
    unsetenv("DSP_MOCK_TRACE_FILE");
    unsetenv("DSP_MOCK_FIXED_MODE");
}

int main(void) {
    alarm(90);
    char orig_cwd[512];
    CHECK(getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
    char reverb_bin[600], mock_bin[600];
    snprintf(reverb_bin, sizeof(reverb_bin), "%s/musicos-dsp-reverb-host", orig_cwd);
    snprintf(mock_bin, sizeof(mock_bin), "%s/dsp_mock_provider", orig_cwd);

    char tmp[] = "/tmp/musicos-dsp-host-test-XXXXXX";
    CHECK(mkdtemp(tmp) != NULL);
    CHECK(chdir(tmp) == 0);
    setenv("SDL_AUDIODRIVER", "disk", 1);
    setenv("MUSICOS_DSP_TEST_FAST_BACKOFF", "1", 1);

    char cfg_dir[128], dsp_dir[128], addon_dir[128];
    snprintf(cfg_dir, sizeof(cfg_dir), "%s/cfg", tmp);
    snprintf(dsp_dir, sizeof(dsp_dir), "%s/dsp.d", tmp);
    snprintf(addon_dir, sizeof(addon_dir), "%s/addons", tmp);
    CHECK(fsutil_mkdir_p(cfg_dir) == 0);
    CHECK(fsutil_mkdir_p(dsp_dir) == 0);
    CHECK(fsutil_mkdir_p(addon_dir) == 0);
    char db_path[560];
    snprintf(db_path, sizeof(db_path), "%s/library.db", cfg_dir);
    setenv("MUSICOS_DB_PATH", db_path, 1);
    setenv("MUSICOS_DSP_DIR", dsp_dir, 1);
    setenv("MUSICOS_DSP_ADDON_DIR", addon_dir, 1);

    write_manifest(dsp_dir, "reverb", "Stereo Reverb", reverb_bin);
    write_manifest(dsp_dir, "mock", "Mock DSP", mock_bin);

    /* Create test WAVs (non-block-aligned frame counts!). */
    char w44a[512], w44b[512], w44long[512], w96[512];
    snprintf(w44a, sizeof(w44a), "%s/a44.wav", tmp);
    snprintf(w44b, sizeof(w44b), "%s/b44.wav", tmp);
    snprintf(w44long, sizeof(w44long), "%s/long44.wav", tmp);
    snprintf(w96, sizeof(w96), "%s/hi96.wav", tmp);
    write_wav_frames(w44a, 44100u, 8000u, 440.0);      /* short non-block-aligned */
    write_wav_frames(w44b, 44100u, 18000u, 660.0);     /* > 250ms SDL buf, 18000 % 512 = 80 */
    write_wav_frames(w44long, 44100u, 52000u, 440.0);  /* > 1s FIFO, 52000 % 512 = 288 */
    write_wav_frames(w96, 96000u, 12000u, 880.0);

    TapCapture tc = { .mu = PTHREAD_MUTEX_INITIALIZER };
    audio_tap_set_sink(tap_cb, &tc);

    /* ---- 1. Disabled passthrough (zero child spawned) ---- */
    dsp_supervisor_start();
    DspSnapshot snap;
    dsp_get_snapshot(&snap);
    CHECK(snap.available == 1 && snap.enabled == 0 && snap.state == DSP_STATE_OFF);
    CHECK(snap.provider_count == 2);

    tap_reset(&tc);
    CHECK(audio_start(w44a) == 0);
    wait_playback_done(8000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    CHECK(tc.last_rate == 44100 && tc.total_frames == 8000u);
    CHECK(dsp_host_active_session_id() == 0u && dsp_host_fault_count() == 0u);
    audio_stop();
    g_pass++;

    /* ---- 2. Live musicos-dsp-reverb-host + dsp.json persistence ---- */
    CHECK(dsp_select_provider("reverb") == 0);
    CHECK(dsp_set_enabled(1) == 0);
    wait_provider_ready("reverb", 3000);
    CHECK(dsp_set_effect("reverb", "reverb", 1, 1, "{\"wet_pct\":45,\"preset\":\"hall\"}") == 0);
    CHECK(dsp_set_effect("reverb", "reverb", 0, 0, "{\"wet_pct\":999}") != 0); /* BAD_PARAMS */

    tap_reset(&tc);
    CHECK(audio_start(w44a) == 0);
    msleep(80);
    CHECK(audio_output_bit_depth() == 32);
    wait_playback_done(8000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    CHECK(tc.last_rate == 44100 && tc.total_frames == 8000u && tc.energy > 0);
    audio_stop();

    /* Verify dsp.json persists across supervisor restart. */
    dsp_config_flush();
    dsp_supervisor_shutdown();
    dsp_supervisor_start();
    wait_provider_ready("reverb", 3000);
    dsp_get_snapshot(&snap);
    CHECK(snap.enabled == 1 && strcmp(snap.selected_provider, "reverb") == 0);
    int found_wet = -1;
    for (int i = 0; i < snap.provider_count; i++) {
        if (strcmp(snap.providers[i].id, "reverb") != 0) continue;
        for (int p = 0; p < snap.providers[i].effects[0].param_count; p++) {
            if (strcmp(snap.providers[i].effects[0].params[p].key, "wet_pct") == 0)
                found_wet = (int)llround(snap.providers[i].effects[0].params[p].val_num);
        }
    }
    CHECK(found_wet == 45);
    g_pass++;

    /* ---- 3. 4x upsampling + fixed 512->2048 + non-block-aligned same-spec gapless ---- */
    clear_mock_env();
    CHECK(dsp_select_provider("mock") == 0);
    wait_provider_ready("mock", 3000);

    tap_reset(&tc);
    CHECK(audio_start(w44long) == 0);
    audio_set_next(w44b);
    int switched = 0;
    char chg[512] = { 0 };
    for (int i = 0; i < 200 && audio_active(); i++) {
        if (audio_take_track_change(chg, sizeof(chg)) && strstr(chg, "b44.wav"))
            switched = 1;
        msleep(40);
    }
    if (!switched && audio_take_track_change(chg, sizeof(chg)) && strstr(chg, "b44.wav"))
        switched = 1;
    CHECK(!audio_active());
    CHECK(switched == 1);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    CHECK(audio_output_bit_depth() == 32);
    CHECK(tc.last_rate == 176400);
    /* Exact output frame count = (52000 + 18000) * 4 = 280000! */
    CHECK(tc.total_frames == 280000u);
    audio_stop();
    g_pass++;

    /* ---- 4. Per-effect unsupported format bypass (96 kHz) ---- */
    tap_reset(&tc);
    CHECK(audio_start(w96) == 0);
    msleep(80);
    dsp_get_snapshot(&snap);
    wait_playback_done(8000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    CHECK(tc.last_rate == 96000 && tc.total_frames == 12000u);
    for (int i = 0; i < snap.provider_count; i++) {
        if (strcmp(snap.providers[i].id, "mock") != 0) continue;
        CHECK(strcmp(snap.providers[i].effects[0].id, "upsampler") == 0);
        CHECK(strcmp(snap.providers[i].effects[0].effective_state, "bypassed") == 0);
        CHECK(strcmp(snap.providers[i].effects[0].bypass_reason, "unsupported_format") == 0);
        CHECK(strcmp(snap.providers[i].effects[1].effective_state, "active") == 0);
    }
    audio_stop();
    g_pass++;

    /* ---- 5. needs_reopen on rate-changing toggle (frozen live session) ---- */
    CHECK(audio_start(w44long) == 0);
    msleep(80);
    (void)dsp_supervisor_take_reopen_needed();
    CHECK(dsp_set_effect("mock", "upsampler", 1, 0, NULL) == 0);
    int reopen = 0;
    for (int i = 0; i < 40; i++) {
        if (dsp_supervisor_take_reopen_needed()) { reopen = 1; break; }
        msleep(20);
    }
    CHECK(reopen == 1);
    audio_stop();
    CHECK(dsp_set_effect("mock", "upsampler", 1, 1, NULL) == 0);
    msleep(60);
    g_pass++;

    /* ---- 6. Mid-stream crash -> immediate 4x libswresample fallback (no output_error) ---- */
    dsp_supervisor_shutdown();
    clear_mock_env();
    setenv("DSP_MOCK_CRASH_AFTER", "2", 1);
    dsp_supervisor_start();
    wait_provider_ready("mock", 3000);
    unsigned f0 = dsp_host_fault_count();
    tap_reset(&tc);
    CHECK(audio_start(w44a) == 0);
    wait_playback_done(8000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    CHECK(dsp_host_fault_count() > f0);
    CHECK(tc.last_rate == 176400 && tc.total_frames > 25000u);
    audio_stop();
    g_pass++;

    /* ---- 7. Single hang -> 50 ms watchdog retires SHM (NEVER reused) + fresh session_id ---- */
    char trace_file[512];
    snprintf(trace_file, sizeof(trace_file), "%s/trace.log", tmp);
    unlink(trace_file);
    dsp_supervisor_shutdown();
    clear_mock_env();
    setenv("DSP_MOCK_HANG_AFTER", "2", 1);
    setenv("DSP_MOCK_TRACE_FILE", trace_file, 1);
    dsp_supervisor_start();
    wait_provider_ready("mock", 3000);
    CHECK(audio_start(w44long) == 0);
    wait_playback_done(10000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    audio_stop();
    dsp_supervisor_shutdown();

    /* Verify trace: first session saw at most seq 1..2 (NEVER reused after hang on block 2!)
     * and recovery used a strictly larger session_id! */
    FILE *tf = fopen(trace_file, "r");
    CHECK(tf != NULL);
    unsigned first_sid = 0u, first_max_seq = 0u, second_sid = 0u;
    unsigned s = 0, q = 0, fr = 0, fl = 0;
    while (fscanf(tf, "session=%u seq=%u frames=%u flags=%u\n", &s, &q, &fr, &fl) == 4) {
        if (first_sid == 0u) first_sid = s;
        if (s == first_sid && q > first_max_seq) first_max_seq = q;
        if (s != first_sid && second_sid == 0u) second_sid = s;
    }
    fclose(tf);
    CHECK(first_sid > 0u && first_max_seq == 2u);
    CHECK(second_sid > first_sid);
    g_pass++;

    /* ---- 8. Frozen-spec violation (bad_frames) -> immediate invalidation + fallback ---- */
    clear_mock_env();
    setenv("DSP_MOCK_BAD_FRAMES_AFTER", "2", 1);
    dsp_supervisor_start();
    wait_provider_ready("mock", 3000);
    f0 = dsp_host_fault_count();
    CHECK(audio_start(w44a) == 0);
    wait_playback_done(8000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    CHECK(dsp_host_fault_count() > f0);
    audio_stop();
    dsp_supervisor_shutdown();
    g_pass++;

    /* ---- 9. Slow cold start (400 ms) must NEVER block audio_start() ---- */
    clear_mock_env();
    setenv("DSP_MOCK_SLOW_START_MS", "400", 1);
    dsp_supervisor_start();
    uint64_t t0 = dsp_monotonic_ms();
    CHECK(audio_start(w44a) == 0);
    uint64_t start_ms = dsp_monotonic_ms() - t0;
    CHECK(start_ms < 200u);
    wait_playback_done(8000);
    CHECK(audio_take_eos() == 1 && audio_output_error() == 0);
    audio_stop();
    dsp_supervisor_shutdown();
    g_pass++;

    /* ---- 10. Add-on manifest validation (standalone vs buildroot mismatch & symlink escape) ---- */
    clear_mock_env();
    char rel_file[512];
    snprintf(rel_file, sizeof(rel_file), "%s/musicos-release", tmp);
    CHECK(fsutil_write_atomic(rel_file, "BUILDROOT_VERSION=2026.02\n", 26) == 0);
    setenv("MUSICOS_RELEASE_FILE", rel_file, 1);

    /* Good standalone addon */
    char a_ok[256], a_ok_bin[320], a_ok_exec[384], a_ok_man[384], a_ok_pj[384];
    snprintf(a_ok, sizeof(a_ok), "%s/good_addon", addon_dir);
    snprintf(a_ok_bin, sizeof(a_ok_bin), "%s/bin", a_ok);
    CHECK(fsutil_mkdir_p(a_ok_bin) == 0);
    snprintf(a_ok_exec, sizeof(a_ok_exec), "%s/run", a_ok_bin);
    CHECK(fsutil_write_atomic(a_ok_exec, "#!/bin/sh\nexit 0\n", 17) == 0);
    CHECK(chmod(a_ok_exec, 0755) == 0);
    snprintf(a_ok_man, sizeof(a_ok_man), "%s/manifest.env", a_ok);
    const char *m_ok = "ADDON_SCHEMA=1\nADDON_KIND=dsp\nPROVIDER_ID=good_addon\nABI_MODE=standalone\n";
    CHECK(fsutil_write_atomic(a_ok_man, m_ok, strlen(m_ok)) == 0);
    snprintf(a_ok_pj, sizeof(a_ok_pj), "%s/provider.json", a_ok);
    const char *p_ok = "{\"name\":\"Good Addon\",\"version\":\"1.0\",\"exec\":\"bin/run\"}\n";
    CHECK(fsutil_write_atomic(a_ok_pj, p_ok, strlen(p_ok)) == 0);

    /* Bad buildroot-version addon (must be rejected) */
    char a_bad[256], a_bad_bin[320], a_bad_exec[384], a_bad_man[384], a_bad_pj[384];
    snprintf(a_bad, sizeof(a_bad), "%s/stale_addon", addon_dir);
    snprintf(a_bad_bin, sizeof(a_bad_bin), "%s/bin", a_bad);
    CHECK(fsutil_mkdir_p(a_bad_bin) == 0);
    snprintf(a_bad_exec, sizeof(a_bad_exec), "%s/run", a_bad_bin);
    CHECK(fsutil_write_atomic(a_bad_exec, "#!/bin/sh\nexit 0\n", 17) == 0);
    CHECK(chmod(a_bad_exec, 0755) == 0);
    snprintf(a_bad_man, sizeof(a_bad_man), "%s/manifest.env", a_bad);
    const char *m_bad = "ADDON_SCHEMA=1\nADDON_KIND=dsp\nPROVIDER_ID=stale_addon\nABI_MODE=buildroot\nBUILDROOT_VERSION=2025.01\n";
    CHECK(fsutil_write_atomic(a_bad_man, m_bad, strlen(m_bad)) == 0);
    snprintf(a_bad_pj, sizeof(a_bad_pj), "%s/provider.json", a_bad);
    CHECK(fsutil_write_atomic(a_bad_pj, p_ok, strlen(p_ok)) == 0);

    /* Bad symlink-escape addon (must be rejected) */
    char a_sym[256], a_sym_bin[320], a_sym_exec[384], a_sym_man[384], a_sym_pj[384];
    snprintf(a_sym, sizeof(a_sym), "%s/sym_addon", addon_dir);
    snprintf(a_sym_bin, sizeof(a_sym_bin), "%s/bin", a_sym);
    CHECK(fsutil_mkdir_p(a_sym_bin) == 0);
    snprintf(a_sym_exec, sizeof(a_sym_exec), "%s/run", a_sym_bin);
    CHECK(symlink("/bin/true", a_sym_exec) == 0);
    snprintf(a_sym_man, sizeof(a_sym_man), "%s/manifest.env", a_sym);
    const char *m_sym = "ADDON_SCHEMA=1\nADDON_KIND=dsp\nPROVIDER_ID=sym_addon\nABI_MODE=standalone\n";
    CHECK(fsutil_write_atomic(a_sym_man, m_sym, strlen(m_sym)) == 0);
    snprintf(a_sym_pj, sizeof(a_sym_pj), "%s/provider.json", a_sym);
    CHECK(fsutil_write_atomic(a_sym_pj, p_ok, strlen(p_ok)) == 0);

    dsp_supervisor_start();
    dsp_get_snapshot(&snap);
    int has_good = 0, has_stale = 0, has_sym = 0;
    for (int i = 0; i < snap.provider_count; i++) {
        if (strcmp(snap.providers[i].id, "good_addon") == 0) has_good = 1;
        if (strcmp(snap.providers[i].id, "stale_addon") == 0) has_stale = 1;
        if (strcmp(snap.providers[i].id, "sym_addon") == 0) has_sym = 1;
    }
    CHECK(has_good == 1 && has_stale == 0 && has_sym == 0);
    dsp_supervisor_shutdown();
    g_pass++;

    /* ---- 11. Stale uninstalled selected_provider falls back cleanly ---- */
    char dsp_json_path[512];
    snprintf(dsp_json_path, sizeof(dsp_json_path), "%s/dsp.json", cfg_dir);
    const char *stale_cfg = "{\"enabled\":true,\"selected_provider\":\"uninstalled_addon\"}\n";
    CHECK(fsutil_write_atomic(dsp_json_path, stale_cfg, strlen(stale_cfg)) == 0);
    /* With built-in providers present, falls back to first available and reaches IDLE. */
    dsp_supervisor_start();
    CHECK(wait_dsp_state(DSP_STATE_IDLE, 4000) == 0);
    dsp_get_snapshot(&snap);
    CHECK(strcmp(snap.selected_provider, "uninstalled_addon") != 0);
    CHECK(snap.active_provider[0] != '\0' &&
          strcmp(snap.active_provider, snap.selected_provider) == 0);
    dsp_supervisor_shutdown();

    /* With zero providers discovered and enabled=true, must land in ERROR (never stuck STARTING). */
    char empty_dir[256];
    snprintf(empty_dir, sizeof(empty_dir), "%s/empty_dsp", tmp);
    CHECK(fsutil_mkdir_p(empty_dir) == 0);
    setenv("MUSICOS_DSP_DIR", empty_dir, 1);
    setenv("MUSICOS_DSP_ADDON_DIR", empty_dir, 1);
    CHECK(fsutil_write_atomic(dsp_json_path, stale_cfg, strlen(stale_cfg)) == 0);
    dsp_supervisor_start();
    dsp_get_snapshot(&snap);
    CHECK(snap.state == DSP_STATE_ERROR && snap.error[0] != '\0');
    CHECK(dsp_set_enabled(0) == 0);
    CHECK(wait_dsp_state(DSP_STATE_OFF, 2000) == 0);
    dsp_supervisor_shutdown();
    g_pass++;

    audio_tap_set_sink(NULL, NULL);
    printf("dsp_host_test: %d/%d PASS\n", g_pass, g_pass);
    return 0;
}
