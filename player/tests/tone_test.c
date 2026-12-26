/* tone_test.c - host check for the synthetic calibration tone.
 *
 *   make tone-test
 */
#define _GNU_SOURCE
#include "daemon/media/media.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int g_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

/* LIB-01: the library scanner and the file browser must agree, so the table
 * itself is the contract. */
static void check_audio_suffixes(void) {
    static const char *const yes[] = {
        "a.flac", "b.MP3", "c.m4a", "d.wav", "e.aac",
        "f.ogg", "g.opus", "h.alac", "i.wma", "/music/dir/Album/track99.Flac",
    };
    static const char *const no[] = {
        "cover.jpg", "notes.txt", "x.dsf", "y.dff", "z.mp4", "noext",
        "", "/music/.hidden",
    };
    for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); i++)
        CHECK(media_is_audio_path(yes[i]) == 1);
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++)
        CHECK(media_is_audio_path(no[i]) == 0);
    CHECK(media_is_audio_path(NULL) == 0);
}

int main(void) {
    check_audio_suffixes();
    MediaDecoder *d = media_decode_open_tone(48000, 1000.0, -20.0);
    if (!d) {
        fprintf(stderr, "FAIL: cannot open tone decoder\n");
        return 1;
    }
    CHECK(d->rate == 48000);
    CHECK(d->channels == 2);
    CHECK(d->bits == 16);

    int32_t buf[1024 * 2];
    long frames = 0;
    double sumsq = 0.0;
    int prev = 0, crossings = 0;
    int32_t peak = 0;

    while (frames < 48000) {
        int n = d->read(d, buf, 1024);
        CHECK(n == 1024);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            int32_t l = buf[2 * i];
            int32_t r = buf[2 * i + 1];
            CHECK(l == r);
            int32_t a = l < 0 ? -l : l;
            if (a > peak) peak = a;
            double v = (double)l / 2147483648.0;
            sumsq += v * v;
            if (i == 0) {
                prev = l;
            } else if ((prev < 0 && l >= 0) || (prev >= 0 && l < 0)) {
                crossings++;
            }
            prev = l;
        }
        frames += n;
    }
    d->close(d);

    double rms = sqrt(sumsq / (double)frames) * 2147483648.0;
    double peak_expect = 0.1 * 2147483647.0;
    double rms_expect = peak_expect / sqrt(2.0);
    printf("tone: peak=%.0f (%.0f) rms=%.0f (%.0f) crossings=%d\n",
           (double)peak, peak_expect, rms, rms_expect, crossings);

    CHECK(fabs((double)peak - peak_expect) / peak_expect < 0.01);
    CHECK(fabs(rms - rms_expect) / rms_expect < 0.02);
    /* 1 kHz for one second: ~2000 sign changes. */
    CHECK(crossings > 1950 && crossings < 2050);

    if (g_fail) {
        fprintf(stderr, "tone_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("tone_test: PASS\n");
    return 0;
}
