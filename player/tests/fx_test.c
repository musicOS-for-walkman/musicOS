/* Sound Effects in the real engine (SDL disk driver, no sound card).
 *
 *   make fx-test && ./fx_test [scenario]
 *
 * Each scenario runs in its own process and reads back what the engine wrote.
 * The helper is tests/fx_stub.c unless MUSICOS_FX names another one. */
#define _GNU_SOURCE
#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/engine.h"
#include "daemon/audio/fx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_fail;
static char g_dir[128], g_a[160], g_b[160], g_hi[160], g_out[160];

static void check(int ok, const char *what) {
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    if (!ok) g_fail = 1;
}

static void wav(const char *path, uint32_t rate, uint32_t n, double f) {
    FILE *o = fopen(path, "wb");
    uint32_t v[2] = { 36 + n * 4, 16 }, r[2] = { rate, rate * 4 }, d = n * 4;
    uint16_t h[2] = { 1, 2 }, t[2] = { 4, 16 };
    fwrite("RIFF", 1, 4, o); fwrite(&v[0], 4, 1, o); fwrite("WAVEfmt ", 1, 8, o);
    fwrite(&v[1], 4, 1, o); fwrite(h, 2, 2, o); fwrite(r, 4, 2, o); fwrite(t, 2, 2, o);
    fwrite("data", 1, 4, o); fwrite(&d, 4, 1, o);
    for (uint32_t i = 0; i < n; i++) {
        int16_t s = (int16_t)lrint(12000 * sin(2 * M_PI * f * i / rate));
        int16_t p[2] = { s, (int16_t)-s };
        fwrite(p, 2, 2, o);
    }
    fclose(o);
}

static double play_out(int max_ds) {
    int i = 0;
    for (; i < max_ds && audio_active(); i++) usleep(100000);
    return i / 10.0;
}

static long out_bytes(void) {
    FILE *f = fopen(g_out, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

static void set(int vinyl, int dsee) {
    audio_settings_fx_write(AUDIO_FX_VINYL, vinyl);
    audio_settings_fx_write(AUDIO_FX_DSEE, dsee);
    audio_fx_apply();
    for (int k = 0; k < FX_COUNT; k++)
        if (k == FX_VINYL ? vinyl : dsee) (void)fx_client_ready((FxKind)k, 5000);
}

static void s_off(void) {
    set(0, 0);
    audio_start(g_a);
    usleep(300000);
    check(g_eng.rate == 44100, "off: stream stays 44.1 kHz");
    check(audio_fx_status(FX_VINYL) == FX_ST_OFF && audio_fx_status(FX_DSEE) == FX_ST_OFF, "off: status");
    play_out(60);
    check(audio_take_eos(), "off: reaches the end");
}

static void s_dsee(void) {
    set(0, 1);
    check(audio_start(g_a) == 0, "dsee: starts");
    usleep(500000);
    check(g_eng.rate == 176400, "dsee: stream runs at 176.4 kHz");
    check(audio_fx_status(FX_DSEE) == FX_ST_ACTIVE, "dsee: status active");
    double p = audio_position_seconds();
    check(p > 0.1 && p < 0.9, "dsee: position in real seconds");
    audio_set_next(g_b);
    char ch[256] = "";
    int got = 0;
    for (int i = 0; i < 60 && !(got = audio_take_track_change(ch, sizeof(ch))); i++) usleep(50000);
    check(got && strstr(ch, "b.wav") != NULL, "dsee: gapless to the next track");
    check(audio_position_seconds() < 0.4, "dsee: position restarts with it");
    audio_seek(1.0);
    usleep(500000);
    p = audio_position_seconds();
    check(p >= 1.0 && p < 1.9, "dsee: seek");
    audio_pause(); usleep(200000);
    double q = audio_position_seconds();
    usleep(300000);
    check(fabs(audio_position_seconds() - q) < 0.02, "dsee: pause holds");
    audio_resume();
    play_out(60);
    check(audio_take_eos() && !audio_output_error(), "dsee: reaches the end");
}

static void s_length(void) {        /* 1 s + 1 s, neither a whole number of blocks */
    set(0, 1);
    audio_start(g_a);
    audio_set_next(g_b);
    size_t written = 0;
    for (int i = 0; i < 500 && audio_active(); i++) { written = g_eng.stream_written; usleep(20000); }
    check(audio_take_eos(), "length: reaches the end");
    check(written == 2 * 88200 * 4, "length: every source frame came out four times");
    if (written != 2 * 88200 * 4) printf("       wrote %zu\n", written);
}

static void s_hires(void) {
    set(1, 1);
    audio_start(g_hi);
    usleep(400000);
    check(g_eng.rate == 96000, "hi-res: rate unchanged");
    check(audio_fx_status(FX_DSEE) == FX_ST_FORMAT, "hi-res: DSEE says not for this file");
    check(audio_fx_status(FX_VINYL) == FX_ST_ACTIVE, "hi-res: vinyl active");
    play_out(60);
    check(audio_take_eos(), "hi-res: reaches the end");
}

static void s_toggle(void) {        /* what the settings rows do */
    set(0, 0);
    audio_start(g_a);
    usleep(300000);
    set(1, 0);
    usleep(300000);
    check(audio_fx_status(FX_VINYL) == FX_ST_ACTIVE, "toggle: vinyl joins mid-track");
    audio_settings_fx_write(AUDIO_FX_DSEE, 1);
    double before = audio_position_seconds();
    audio_fx_dsee_changed();
    usleep(300000);
    double after = audio_position_seconds();
    check(g_eng.rate == 176400 && audio_fx_status(FX_DSEE) == FX_ST_ACTIVE, "toggle: DSEE reopens the stream");
    check(after >= before - 0.05 && after < before + 0.8, "toggle: same place in the track");
    audio_pause(); usleep(200000);
    audio_settings_fx_write(AUDIO_FX_BYPASS, 1);
    audio_fx_dsee_changed();
    usleep(200000);
    check(audio_paused() && g_eng.rate == 44100, "toggle: bypass while paused stays paused");
    check(audio_fx_status(FX_DSEE) == FX_ST_OFF, "toggle: bypass reports off");
    audio_resume();
    play_out(60);
    check(audio_take_eos(), "toggle: reaches the end");
}

static void s_broken(const char *what, int vinyl, int dsee) {
    setenv("FX_STUB", what, 1);
    set(vinyl, dsee);
    audio_start(g_a);
    double t = play_out(80);
    char msg[96];
    snprintf(msg, sizeof(msg), "%s: track still plays to the end", what);
    check(audio_take_eos() && !audio_output_error() && t < 5.0, msg);
    snprintf(msg, sizeof(msg), "%s: reported as failed", what);
    check(audio_fx_status(vinyl ? FX_VINYL : FX_DSEE) == FX_ST_FAILED, msg);
}
static void s_crash_d(void) { s_broken("crash:40", 0, 1); }
static void s_crash_v(void) { s_broken("crash:40", 1, 0); }
static void s_hang_d(void) { s_broken("hang:40", 0, 1); }
static void s_hang_v(void) { s_broken("hang:40", 1, 0); }
static void s_nostart(void) { s_broken("nostart", 0, 1); }

static const struct { const char *name; void (*run)(void); } k_all[] = {
    { "off", s_off }, { "dsee", s_dsee }, { "length", s_length }, { "hires", s_hires },
    { "toggle", s_toggle }, { "crash-dsee", s_crash_d }, { "crash-vinyl", s_crash_v },
    { "hang-dsee", s_hang_d }, { "hang-vinyl", s_hang_v }, { "nostart", s_nostart },
};
#define N ((int)(sizeof(k_all) / sizeof(k_all[0])))

static int one(int i) {
    alarm(40);
    snprintf(g_dir, sizeof(g_dir), "/tmp/fx-test-%d-%s", (int)getpid(), k_all[i].name);
    char cmd[200];
    snprintf(cmd, sizeof(cmd), "mkdir -p %s", g_dir);
    if (system(cmd) != 0) return 2;
    snprintf(g_a, sizeof(g_a), "%s/a.wav", g_dir);
    snprintf(g_b, sizeof(g_b), "%s/b.wav", g_dir);
    snprintf(g_hi, sizeof(g_hi), "%s/hi.wav", g_dir);
    snprintf(g_out, sizeof(g_out), "%s/out.raw", g_dir);
    int len = !strcmp(k_all[i].name, "length") ? 88200 : 100001;
    wav(g_a, 44100, (uint32_t)len, 440);
    wav(g_b, 44100, (uint32_t)len, 660);
    wav(g_hi, 96000, 150000, 440);
    setenv("SDL_AUDIODRIVER", "disk", 1);
    setenv("SDL_AUDIO_DRIVER", "disk", 1);
    setenv("SDL_AUDIO_DISK_OUTPUT_FILE", g_out, 1);
    setenv("MUSICOS_CONFIG_DIR", g_dir, 1);
    setenv("HOME", g_dir, 1);
    if (!getenv("MUSICOS_FX")) setenv("MUSICOS_FX", "./fx_stub", 1);
    printf("== %s ==\n", k_all[i].name);
    k_all[i].run();
    audio_stop();
    fx_client_shutdown();
    check(waitpid(-1, NULL, WNOHANG) < 0, "no helper left behind");
    check(out_bytes() != 0, "output written");
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
    if (!getenv("FX_KEEP")) (void)!system(cmd);
    return g_fail;
}

int main(int argc, char **argv) {
    int bad = 0;
    for (int i = 0; i < N; i++) {
        if (argc > 1 && strcmp(argv[1], k_all[i].name)) continue;
        fflush(stdout);
        pid_t p = fork();
        if (p == 0) exit(one(i));
        int st = 0;
        waitpid(p, &st, 0);
        if (st) { printf("  FAILED %s (status %d)\n", k_all[i].name, st); bad = 1; }
    }
    printf(bad ? "fx_test: FAILED\n" : "fx_test: OK\n");
    return bad;
}
