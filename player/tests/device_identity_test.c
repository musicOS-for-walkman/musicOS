/* tests/device_identity_test.c - unit tests for shared/device_identity.c. */
#include "shared/device_identity.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(cond) do {                                                \
    if (!(cond)) {                                                      \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1);                                                        \
    }                                                                   \
} while (0)

static void write_file(const char *path, const void *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (len > 0) CHECK(fwrite(buf, 1, len, f) == len);
    CHECK(fclose(f) == 0);
}

static void rm_if_exists(const char *path) {
    (void)unlink(path);
}

static void clear_nvp(const char *nvp_dir) {
    char p[256];
    snprintf(p, sizeof(p), "%s/007", nvp_dir); rm_if_exists(p);
    snprintf(p, sizeof(p), "%s/011", nvp_dir); rm_if_exists(p);
    snprintf(p, sizeof(p), "%s/033", nvp_dir); rm_if_exists(p);
}

int main(void) {
    char tmpl[] = "/tmp/musicos-devid-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);

    char nvp[256], rel[256], node[300];
    snprintf(nvp, sizeof(nvp), "%s/nvp", dir);
    snprintf(rel, sizeof(rel), "%s/musicos-release", dir);
    CHECK(mkdir(nvp, 0755) == 0);

    DeviceIdentityCheck c;

    /* 1. Missing NVP & release -> silent pass. */
    device_identity_check_paths(rel, nvp, &c);
    CHECK(!c.mismatch);

    /* 2. ZX300A hardware + zx300a image -> match. */
    write_file(rel, "name=musicOS\nboard=NW-ZX300A (MT8590)\ndevice=zx300a\n", 51);
    snprintf(node, sizeof(node), "%s/033", nvp);
    write_file(node, "NW-ZX300A\0\0\0", 12);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(!c.mismatch);
    CHECK(!strcmp(c.hw_target, "zx300a"));
    CHECK(!strcmp(c.image_target, "zx300a"));

    /* 3. International NW-ZX300 + zx300a image -> match (same family). */
    write_file(node, "NW-ZX300\r\n", 10);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(!c.mismatch);
    CHECK(!strcmp(c.hw_target, "zx300a"));
    CHECK(!strcmp(c.hw_label, "NW-ZX300"));

    /* 4. WM1A hardware + wm1a image -> match. */
    write_file(rel, "name=musicOS\nboard=NW-WM1A (MT8590)\ndevice=wm1a\n", 48);
    write_file(node, "NW-WM1A\0", 8);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(!c.mismatch);

    /* 5. WM1Z hardware + wm1a image -> mismatch. */
    write_file(node, "NW-WM1Z\0", 8);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(c.mismatch);
    CHECK(!strcmp(c.hw_target, "wm1z"));
    CHECK(!strcmp(c.hw_label, "NW-WM1Z"));
    CHECK(!strcmp(c.image_target, "wm1a"));
    CHECK(!strcmp(c.image_label, "NW-WM1A"));

    /* 6. WM1A hardware + zx300a image -> mismatch. */
    write_file(rel, "name=musicOS\nboard=NW-ZX300A (MT8590)\ndevice=zx300a\n", 51);
    write_file(node, "NW-WM1A\0", 8);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(c.mismatch);
    CHECK(!strcmp(c.hw_label, "NW-WM1A"));
    CHECK(!strcmp(c.image_label, "NW-ZX300A"));

    /* 7. KAS fallback when FPI is absent. */
    clear_nvp(nvp);
    snprintf(node, sizeof(node), "%s/011", nvp);
    write_file(node, "2b07114f00000000", 16);
    write_file(rel, "board=NW-WM1A (MT8590)\n", 23);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(c.mismatch);
    CHECK(!strcmp(c.hw_target, "wm1z"));
    CHECK(!strcmp(c.image_target, "wm1a"));

    /* 8. MID fallback when FPI and KAS are absent. */
    clear_nvp(nvp);
    snprintf(node, sizeof(node), "%s/007", nvp);
    uint8_t mid_wm1z[4] = { 0x08, 0x00, 0x00, 0x21 };
    write_file(node, mid_wm1z, sizeof(mid_wm1z));
    write_file(rel, "device=\"wm1a\"\n", 14);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(c.mismatch);
    CHECK(!strcmp(c.hw_target, "wm1z"));

    /* 9. Unknown NVP model -> silent pass (no false positive). */
    clear_nvp(nvp);
    snprintf(node, sizeof(node), "%s/033", nvp);
    write_file(node, "NW-A55\0", 7);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(!c.mismatch);

    /* 10. Quoted/comment/git lines with "WM1Z" must not trigger false match. */
    write_file(rel, "name=musicOS\nboard=NW-WM1A (MT8590)\ndevice=wm1a\ngit=feat-WM1Z\n", 62);
    write_file(node, "NW-WM1A\0", 8);
    device_identity_check_paths(rel, nvp, &c);
    CHECK(!c.mismatch);

    clear_nvp(nvp);
    rm_if_exists(rel);
    (void)rmdir(nvp);
    (void)rmdir(dir);
    puts("device_identity_test: PASS");
    return 0;
}
