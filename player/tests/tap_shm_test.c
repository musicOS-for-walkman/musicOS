/* tap_shm_test.c - the SHM PCM ring (core/tap_shm.c).
 *
 * Covers the publisher/reader contract the shell depends on: a fresh ring,
 * a short window, wrap-around past the ring size, and refusal of a stale
 * mapping (magic/version mismatch).
 *
 *   make tap-test
 */
#define _GNU_SOURCE
#include "shared/wire/tap_shm.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

#define NAME "/musicos-tap-test"

int main(void) {
    tap_shm_unlink(NAME);
    TapShm *pub = tap_shm_create(NAME);
    CHECK(pub != NULL);

    /* Nothing published yet: the reader sees no data, not garbage. */
    TapReader *rd = tap_reader_open(NAME);
    CHECK(rd != NULL);
    static int16_t buf[MUSICOS_TAP_FRAMES * 2];
    CHECK(tap_reader_read(rd, buf, 64, NULL, NULL) == 0);

    /* A known ramp: frame i carries (i, -i). */
    static int16_t sig[100 * 2];
    for (int i = 0; i < 100; i++) {
        sig[i * 2 + 0] = (int16_t)i;
        sig[i * 2 + 1] = (int16_t)-i;
    }
    tap_shm_publish(pub, sig, 100, 44100, 1);
    int rate = 0, sources = 0;
    int n = tap_reader_read(rd, buf, 100, &rate, &sources);
    CHECK(n == 100);
    CHECK(rate == 44100);
    CHECK(sources == 1);
    CHECK(buf[0] == 0 && buf[1] == 0);
    CHECK(buf[198] == 99 && buf[199] == -99);

    /* A short read returns the newest frames, still in order. */
    n = tap_reader_read(rd, buf, 10, NULL, NULL);
    CHECK(n == 10);
    CHECK(buf[0] == 90 && buf[18] == 99);

    /* Wrap: publish two ring lengths; the reader must return the tail. */
    for (int round = 0; round < 2; round++) {
        for (unsigned i = 0; i < MUSICOS_TAP_FRAMES; i++) {
            sig[0] = (int16_t)(i + round * MUSICOS_TAP_FRAMES);
            sig[1] = 7;
            tap_shm_publish(pub, sig, 1, 44100, 1);
        }
    }
    n = tap_reader_read(rd, buf, MUSICOS_TAP_FRAMES, NULL, NULL);
    CHECK(n == (int)MUSICOS_TAP_FRAMES);
    CHECK(buf[(n - 1) * 2 + 1] == 7);

    /* Incremental peak & overload meter: first call seeds clip_seq without
     * flashing historical clips; idle calls return 0; new audio + clip_seq
     * bump report exact peak and latched clip. */
    tap_shm_note_clip(pub);
    uint64_t cur = 0;
    uint32_t cseq = UINT32_MAX;
    int peak = 0, clipped = 0;
    CHECK(tap_reader_meter(rd, &cur, &cseq, &peak, &clipped) == 1);
    CHECK(clipped == 0);
    CHECK(tap_reader_meter(rd, &cur, &cseq, &peak, &clipped) == 0);
    CHECK(peak == 0 && clipped == 0);
    sig[0] = -16384;
    sig[1] = 8192;
    tap_shm_publish(pub, sig, 1, 48000, 4);
    tap_shm_note_clip(pub);
    CHECK(tap_reader_meter(rd, &cur, &cseq, &peak, &clipped) == 1);
    CHECK(peak == 16384 && clipped == 1);
    CHECK(tap_reader_meter(rd, &cur, &cseq, &peak, &clipped) == 0);
    CHECK(clipped == 0);

    /* The reader refuses a ring it cannot validate. */
    tap_reader_close(rd);
    int fd = shm_open(NAME, O_RDWR, 0660);
    CHECK(fd >= 0);
    MusicosTapShm *raw = mmap(NULL, sizeof(*raw), PROT_READ | PROT_WRITE,
                              MAP_SHARED, fd, 0);
    CHECK(raw != MAP_FAILED);
    raw->magic = 0xdeadbeefu;
    munmap(raw, sizeof(*raw));
    close(fd);
    CHECK(tap_reader_open(NAME) == NULL);

    tap_shm_destroy(pub);
    tap_shm_unlink(NAME);
    if (failures) {
        printf("tap_shm_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("tap_shm_test: OK (empty/ramp/short/wrap/stale-magic)\n");
    return 0;
}
