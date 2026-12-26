/* ums_test.c - host test for bootui/ums.c.
 *
 * Builds a fake android_usb sysfs tree and fake block devices, then checks the
 * gadget sequence and the mount bookkeeping without a Walkman.  Mounts are
 * skipped (UMS_SKIP_MOUNT) because the test does not run as root and must not
 * touch the build host's /contents or /system.
 */
#define _GNU_SOURCE
#include "ums.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
static char root[256];
static char fsg[768];
static char devroot[768];

static void check(int cond, const char *what) {
    if (cond) {
        printf("PASS %s\n", what);
    } else {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void mkdirs(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(tmp, 0755);
        *p = '/';
    }
    mkdir(tmp, 0755);
}

static void touch(const char *path) {
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

static void read_str(const char *path, char *buf, size_t n) {
    buf[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t r = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[r] = 0;
    while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r')) buf[--r] = 0;
}

int main(void) {
    snprintf(root, sizeof root, "/tmp/ums_test.XXXXXX");
    if (!mkdtemp(root)) { perror("mkdtemp"); return 1; }

    char path[1024];
    snprintf(fsg, sizeof fsg, "%s/sys/android_usb/android0", root);
    mkdirs(fsg);
    const char *attrs[] = { "enable", "functions", "idVendor", "idProduct" };
    for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++) {
        snprintf(path, sizeof path, "%s/%s", fsg, attrs[i]);
        touch(path);
    }
    const char *luns[] = { "f_mass_storage/lun", "f_mass_storage/lun1",
                           "f_mass_storage/lun2", "f_mass_storage/nluns" };
    for (size_t i = 0; i < sizeof(luns) / sizeof(luns[0]); i++) {
        snprintf(path, sizeof path, "%s/%s", fsg, luns[i]);
        if (strstr(luns[i], "nluns")) { touch(path); continue; }
        mkdirs(path);
        snprintf(path, sizeof path, "%s/%s/file", fsg, luns[i]);
        touch(path);
    }

    snprintf(devroot, sizeof devroot, "%s/dev", root);
    snprintf(path, sizeof path, "%s/dev/block", devroot);
    mkdirs(path);
    const char *devs[] = { "mmcblk0p29", "mmcblk0", "mmcblk1" };
    for (size_t i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        snprintf(path, sizeof path, "%s/dev/block/%s", devroot, devs[i]);
        touch(path);
    }

    setenv("UMS_SYSFS_ROOT", fsg, 1);
    setenv("UMS_DEV_ROOT", devroot, 1);
    setenv("UMS_SKIP_MOUNT", "1", 1);
    setenv("UMS_SKIP_NODES", "1", 1);
    setenv("UMS_SKIP_DRIVER", "1", 1);

    char en[32], fn[64], nl[16], file[512];
    char err[128] = "";

    int in = 0, em = 0, sd = 0;
    ums_probe(&in, &em, &sd);
    check(in && em && sd, "probe sees all three devices");

    check(ums_start(1, 0, 1, err, sizeof err) == 0, "start internal+sd");
    check(ums_active() == 1, "active after start");
    snprintf(path, sizeof path, "%s/enable", fsg);
    read_str(path, en, sizeof en);
    check(strcmp(en, "1") == 0, "gadget enabled");
    snprintf(path, sizeof path, "%s/functions", fsg);
    read_str(path, fn, sizeof fn);
    check(strcmp(fn, "mass_storage") == 0, "functions=mass_storage");
    snprintf(path, sizeof path, "%s/f_mass_storage/nluns", fsg);
    read_str(path, nl, sizeof nl);
    check(strcmp(nl, "3") == 0, "nluns covers LUN2");
    snprintf(path, sizeof path, "%s/f_mass_storage/lun/file", fsg);
    read_str(path, file, sizeof file);
    char want[1024];
    snprintf(want, sizeof want, "%s/dev/block/mmcblk0p29", devroot);
    check(strcmp(file, want) == 0, "LUN0 backed by p29");
    snprintf(path, sizeof path, "%s/f_mass_storage/lun1/file", fsg);
    read_str(path, file, sizeof file);
    check(file[0] == 0, "LUN1 left empty");
    snprintf(path, sizeof path, "%s/f_mass_storage/lun2/file", fsg);
    read_str(path, file, sizeof file);
    snprintf(want, sizeof want, "%s/dev/block/mmcblk1", devroot);
    check(strcmp(file, want) == 0, "LUN2 backed by the SD card");

    err[0] = 0;
    check(ums_stop(err, sizeof err) == 0, "stop");
    check(ums_active() == 0, "inactive after stop");
    snprintf(path, sizeof path, "%s/enable", fsg);
    read_str(path, en, sizeof en);
    check(strcmp(en, "0") == 0, "gadget disabled");
    for (size_t i = 0; i < sizeof(luns) / sizeof(luns[0]); i++) {
        if (strstr(luns[i], "nluns")) continue;
        snprintf(path, sizeof path, "%s/%s/file", fsg, luns[i]);
        read_str(path, file, sizeof file);
        check(file[0] == 0, "LUN file cleared on stop");
    }

    check(ums_start(0, 1, 0, err, sizeof err) == 0, "start raw eMMC");
    snprintf(path, sizeof path, "%s/f_mass_storage/nluns", fsg);
    read_str(path, nl, sizeof nl);
    check(strcmp(nl, "2") == 0, "nluns covers LUN1");
    snprintf(path, sizeof path, "%s/f_mass_storage/lun1/file", fsg);
    read_str(path, file, sizeof file);
    snprintf(want, sizeof want, "%s/dev/block/mmcblk0", devroot);
    check(strcmp(file, want) == 0, "LUN1 backed by the raw eMMC");
    ums_stop(err, sizeof err);

    err[0] = 0;
    check(ums_start(0, 0, 0, err, sizeof err) != 0, "empty selection rejected");
    check(strstr(err, "at least one") != NULL, "empty selection message");

    /* Missing f_mass_storage: start must fail cleanly and stay inactive. */
    char empty[768];
    snprintf(empty, sizeof empty, "%s/empty", root);
    mkdirs(empty);
    setenv("UMS_SYSFS_ROOT", empty, 1);
    err[0] = 0;
    check(ums_start(1, 0, 0, err, sizeof err) != 0, "no f_mass_storage rejected");
    check(strstr(err, "f_mass_storage") != NULL, "no f_mass_storage message");
    check(ums_active() == 0, "inactive after failed start");

    if (failures == 0) printf("ums_test: all checks passed\n");
    else printf("ums_test: %d failure(s)\n", failures);

    /* Keep the tree for inspection only when the test fails. */
    if (failures == 0) {
        char cmd[600];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
        if (system(cmd) != 0) { /* best effort */ }
    }
    return failures ? 1 : 0;
}
