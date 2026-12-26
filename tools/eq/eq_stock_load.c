// SPDX-License-Identifier: GPL-2.0
/*
 * musicOS CXD3778GF stock tone-table loader.
 *
 * The stock Sony audio service is not started by musicOS, so the driver's
 * tone_control_table[] can still be all zero after boot.  Writing an all-zero
 * table to the codec is not a valid flat response.  This tool extracts the
 * stock "sg" table (slot 5) from the device's original tc_*.tbl, appends the
 * driver checksum (sum + xor), writes it to tct_sg, and optionally asks the
 * GPL helper module to push it into tone RAM.
 *
 * This reads a Sony firmware data file at runtime; the file is not copied into
 * the musicOS repository or rootfs.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SLOT_BYTES 320
#define SLOT_COUNT 9
#define SG_SLOT 5
#define TCT_PATH "/proc/icx_audio_cxd3778gf_data/tct_sg"
#define APPLY_PATH "/proc/cxd3778gf_tone_apply"

static const char *default_stock[] = {
    "/system/usr/share/audio_dac/tc_1290.tbl",
    "/system/usr/share/audio_dac/tc_1288.tbl",
};

static int write_all(int fd, const void *buf, size_t n) {
    const unsigned char *p = buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int read_slot(const char *path, unsigned char out[SLOT_BYTES]) {
    unsigned char buf[SLOT_BYTES * SLOT_COUNT + 8];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t need = sizeof(buf);
    size_t got = 0;
    while (got < need) {
        ssize_t r = read(fd, buf + got, need - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got < SLOT_BYTES * SLOT_COUNT) return -1;
    memcpy(out, buf + SG_SLOT * SLOT_BYTES, SLOT_BYTES);
    return 0;
}

static int all_zero(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (p[i]) return 0;
    return 1;
}

static void seal(const unsigned char body[SLOT_BYTES], unsigned char out[SLOT_BYTES + 8]) {
    uint32_t sum = 0, xorv = 0;
    memcpy(out, body, SLOT_BYTES);
    for (size_t i = 0; i < SLOT_BYTES; i++) {
        sum += body[i];
        xorv ^= (uint32_t)body[i] << ((i & 3) * 8);
    }
    out[SLOT_BYTES + 0] = (unsigned char)(sum);
    out[SLOT_BYTES + 1] = (unsigned char)(sum >> 8);
    out[SLOT_BYTES + 2] = (unsigned char)(sum >> 16);
    out[SLOT_BYTES + 3] = (unsigned char)(sum >> 24);
    out[SLOT_BYTES + 4] = (unsigned char)(xorv);
    out[SLOT_BYTES + 5] = (unsigned char)(xorv >> 8);
    out[SLOT_BYTES + 6] = (unsigned char)(xorv >> 16);
    out[SLOT_BYTES + 7] = (unsigned char)(xorv >> 24);
}

static int write_file(const char *path, const void *buf, size_t n) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    int rc = write_all(fd, buf, n);
    close(fd);
    return rc;
}

int main(int argc, char **argv) {
    const char *stock = NULL;
    int apply = 1;
    int quiet = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--stock") && i + 1 < argc) {
            stock = argv[++i];
        } else if (!strcmp(argv[i], "--no-apply")) {
            apply = 0;
        } else if (!strcmp(argv[i], "--quiet")) {
            quiet = 1;
        } else if (!strcmp(argv[i], "--help")) {
            printf("usage: %s [--stock PATH] [--no-apply] [--quiet]\n", argv[0]);
            return 0;
        } else {
            fprintf(stderr, "musicos-eq-stock: unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    unsigned char body[SLOT_BYTES];
    const char *used = NULL;
    if (stock) {
        if (read_slot(stock, body) == 0 && !all_zero(body, sizeof(body))) {
            used = stock;
        }
    } else {
        for (size_t i = 0; i < sizeof(default_stock) / sizeof(default_stock[0]); i++) {
            if (read_slot(default_stock[i], body) == 0 &&
                !all_zero(body, sizeof(body))) {
                used = default_stock[i];
                break;
            }
        }
    }
    if (!used) {
        fprintf(stderr, "musicos-eq-stock: no non-zero stock slot %d found\n", SG_SLOT);
        return 1;
    }

    unsigned char sealed[SLOT_BYTES + 8];
    seal(body, sealed);
    if (write_file(TCT_PATH, sealed, sizeof(sealed)) != 0) {
        fprintf(stderr, "musicos-eq-stock: write %s failed: %s\n", TCT_PATH, strerror(errno));
        return 1;
    }
    if (!quiet)
        fprintf(stderr, "musicos-eq-stock: loaded slot %d from %s\n", SG_SLOT, used);

    if (apply) {
        static const char cmd[] = "apply 5\n";
        if (write_file(APPLY_PATH, cmd, sizeof(cmd) - 1) != 0) {
            fprintf(stderr, "musicos-eq-stock: apply failed: %s (module missing?)\n", strerror(errno));
            return 1;
        }
        if (!quiet)
            fprintf(stderr, "musicos-eq-stock: applied slot 5\n");
    }
    return 0;
}
