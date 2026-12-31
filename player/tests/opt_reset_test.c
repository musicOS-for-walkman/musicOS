/* opt_reset_test.c - unit tests for /opt3 usage analysis and selective reset. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daemon/storage/opt_state.h"

static void mkdir_p(const char *path) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            (void)mkdir(buf, 0755);
            *p = '/';
        }
    }
    (void)mkdir(buf, 0755);
}

static void write_dummy(const char *base, const char *rel, size_t nbytes) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", base, rel);
    char *slash = strrchr(path, '/');
    if (slash) {
        *slash = 0;
        mkdir_p(path);
        *slash = '/';
    }
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    unsigned char block[256];
    memset(block, 0x5A, sizeof(block));
    while (nbytes > 0) {
        size_t chunk = nbytes < sizeof(block) ? nbytes : sizeof(block);
        assert(fwrite(block, 1, chunk, f) == chunk);
        nbytes -= chunk;
    }
    assert(fclose(f) == 0);
}

static int path_exists(const char *base, const char *rel) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", base, rel);
    struct stat st;
    return lstat(path, &st) == 0;
}

static void rm_rf_tmp(const char *path) {
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", path);
    (void)system(cmd);
}

static void assert_protected_intact(const char *root, const char *external_file) {
    assert(path_exists(root, "musicOS/rootfs-a.ext4"));
    assert(path_exists(root, "musicOS/rootfs-b.ext4"));
    assert(path_exists(root, "musicOS/p8-wm1a.img"));
    assert(path_exists(root, "musicOS/boot.default"));
    assert(path_exists(root, "prein_data/factory.bin"));
    assert(path_exists(root, "musicOS/data/bt/libbt.so"));
    assert(path_exists(root, "musicOS/data/dac/ovt.bin"));
    assert(path_exists(root, "musicOS/data/font.otf"));
    assert(path_exists(root, "musicOS/data/ssh/authorized_keys"));
    assert(path_exists(root, "musicOS/data/wifi/modules/wlan_mt.ko"));
    assert(path_exists(root, "musicOS/data/eq/stock_sg.bin"));
    /* Anchor dirs survive reset. */
    assert(path_exists(root, "musicOS/data/bluetooth"));
    assert(path_exists(root, "musicOS/data/wifi"));
    assert(path_exists(root, "musicOS/data/eq"));
    assert(path_exists(root, "musicOS/addons"));
    struct stat st;
    assert(lstat(external_file, &st) == 0);
}

int main(void) {
    char root_tpl[] = "/tmp/musicos-opt-test-XXXXXX";
    char *root = mkdtemp(root_tpl);
    assert(root != NULL);

    char ext_tpl[] = "/tmp/musicos-opt-ext-XXXXXX";
    char *ext_dir = mkdtemp(ext_tpl);
    assert(ext_dir != NULL);
    write_dummy(ext_dir, "keep.txt", 4096);
    char ext_file[512];
    snprintf(ext_file, sizeof(ext_file), "%s/keep.txt", ext_dir);

    /* Firmware & stock factory files (protected). */
    write_dummy(root, "musicOS/rootfs-a.ext4", 16384);
    write_dummy(root, "musicOS/rootfs-b.ext4", 16384);
    write_dummy(root, "musicOS/p8-wm1a.img", 8192);
    write_dummy(root, "musicOS/boot.default", 32);
    write_dummy(root, "prein_data/factory.bin", 12288);

    /* Protected hardware/system files inside musicOS/data. */
    write_dummy(root, "musicOS/data/bt/libbt.so", 8192);
    write_dummy(root, "musicOS/data/dac/ovt.bin", 4096);
    write_dummy(root, "musicOS/data/font.otf", 8192);
    write_dummy(root, "musicOS/data/ssh/authorized_keys", 256);
    write_dummy(root, "musicOS/data/wifi/modules/wlan_mt.ko", 8192);
    write_dummy(root, "musicOS/data/eq/stock_sg.bin", 4096);

    /* Cache. */
    write_dummy(root, "musicOS/data/cache/art/deadbeef-448.argb", 12288);
    write_dummy(root, "musicOS/data/cover-cache/01.bin", 8192);
    write_dummy(root, "musicOS/data/musicosd.log", 4096);
    write_dummy(root, "musicOS/data/power.log.1", 4096);
    write_dummy(root, "musicOS/data/power.state", 128);
    char link_path[512];
    snprintf(link_path, sizeof(link_path), "%s/musicOS/data/cache/outside_link",
             root);
    assert(symlink(ext_file, link_path) == 0);

    /* Library. */
    write_dummy(root, "musicOS/data/library.db", 16384);
    write_dummy(root, "musicOS/data/library.db-wal", 4096);
    write_dummy(root, "musicOS/data/library.db-shm", 4096);
    write_dummy(root, "musicOS/data/loudness.db", 8192);
    write_dummy(root, "musicOS/data/ignored.dirs", 128);
    write_dummy(root, "musicOS/data/session.state", 256);
    write_dummy(root, "musicOS/data/session.queue", 512);

    /* Installed add-ons. */
    write_dummy(root, "musicOS/addons/bluealsa/libbluealsa.so", 12288);

    /* Personal settings. */
    write_dummy(root, "musicOS/data/audio.conf", 256);
    write_dummy(root, "musicOS/data/power.conf", 256);
    write_dummy(root, "musicOS/data/theme.conf", 128);
    write_dummy(root, "musicOS/data/volume.conf", 64);
    write_dummy(root, "musicOS/data/volume_cal_hp.conf", 512);
    write_dummy(root, "musicOS/data/frontends/shell.json", 512);
    write_dummy(root, "musicOS/data/bluetooth/AA:BB:CC:DD:EE:FF/info", 512);
    write_dummy(root, "musicOS/data/web/tokens.json", 512);
    write_dummy(root, "musicOS/data/wifi/prefs.json", 256);
    write_dummy(root, "musicOS/data/wifi/wpa_supplicant.conf", 256);
    write_dummy(root, "musicOS/data/eq/current.conf", 256);
    write_dummy(root, "musicOS/data/eq/profiles/hd800.conf", 256);

    char data_dir[512], addons_dir[512];
    snprintf(data_dir, sizeof(data_dir), "%s/musicOS/data", root);
    snprintf(addons_dir, sizeof(addons_dir), "%s/musicOS/addons", root);

    /* 1. Initial scan reports all 6 categories non-zero. */
    OptUsage u0;
    assert(opt_state_scan_at(root, data_dir, addons_dir, &u0) == 0);
    assert(u0.available == 1);
    assert(u0.total_bytes > 0);
    assert(u0.firmware_bytes > 0);
    assert(u0.cache_bytes > 0);
    assert(u0.library_bytes > 0);
    assert(u0.addons_bytes > 0);
    assert(u0.settings_bytes > 0);
    assert(u0.system_bytes > 0);

    /* 2. Empty mask must be rejected without modifying anything. */
    OptResetResult rr;
    assert(opt_state_reset_at(root, data_dir, addons_dir, 0, &rr) < 0);
    assert(path_exists(root, "musicOS/data/cache/art/deadbeef-448.argb"));

    /* 3. Reset Cache only. */
    assert(opt_state_reset_at(root, data_dir, addons_dir, OPT_RESET_CACHE,
                              &rr) == 0);
    assert(rr.errors == 0 && rr.deleted_files >= 5 && rr.freed_bytes > 0);
    assert(!path_exists(root, "musicOS/data/cache/art/deadbeef-448.argb"));
    assert(!path_exists(root, "musicOS/data/cover-cache/01.bin"));
    assert(!path_exists(root, "musicOS/data/musicosd.log"));
    assert(!path_exists(root, "musicOS/data/power.log.1"));
    assert(!path_exists(root, "musicOS/data/power.state"));
    assert(!path_exists(root, "musicOS/data/cache/outside_link"));
    assert(path_exists(root, "musicOS/data/library.db"));
    assert(path_exists(root, "musicOS/addons/bluealsa/libbluealsa.so"));
    assert(path_exists(root, "musicOS/data/theme.conf"));
    assert_protected_intact(root, ext_file);

    OptUsage u1;
    assert(opt_state_scan_at(root, data_dir, addons_dir, &u1) == 0);
    assert(u1.cache_bytes == 0);
    assert(u1.library_bytes == u0.library_bytes);
    assert(u1.addons_bytes == u0.addons_bytes);
    assert(u1.settings_bytes == u0.settings_bytes);
    assert(u1.firmware_bytes == u0.firmware_bytes);
    assert(u1.system_bytes == u0.system_bytes);

    /* 4. Reset Library only. */
    assert(opt_state_reset_at(root, data_dir, addons_dir, OPT_RESET_LIBRARY,
                              &rr) == 0);
    assert(rr.errors == 0 && rr.deleted_files == 7);
    assert(!path_exists(root, "musicOS/data/library.db"));
    assert(!path_exists(root, "musicOS/data/library.db-wal"));
    assert(!path_exists(root, "musicOS/data/loudness.db"));
    assert(!path_exists(root, "musicOS/data/session.queue"));
    assert(path_exists(root, "musicOS/addons/bluealsa/libbluealsa.so"));
    assert(path_exists(root, "musicOS/data/audio.conf"));
    assert_protected_intact(root, ext_file);

    OptUsage u2;
    assert(opt_state_scan_at(root, data_dir, addons_dir, &u2) == 0);
    assert(u2.library_bytes == 0);
    assert(u2.addons_bytes == u0.addons_bytes);
    assert(u2.settings_bytes == u0.settings_bytes);

    /* 5. Reset Add-ons only. */
    assert(opt_state_reset_at(root, data_dir, addons_dir, OPT_RESET_ADDONS,
                              &rr) == 0);
    assert(rr.errors == 0 && rr.deleted_files == 1);
    assert(!path_exists(root, "musicOS/addons/bluealsa/libbluealsa.so"));
    assert(path_exists(root, "musicOS/data/audio.conf"));
    assert_protected_intact(root, ext_file);

    OptUsage u3;
    assert(opt_state_scan_at(root, data_dir, addons_dir, &u3) == 0);
    assert(u3.addons_bytes == 0);
    assert(u3.settings_bytes == u0.settings_bytes);

    /* 6. Reset Personal Settings only. */
    assert(opt_state_reset_at(root, data_dir, addons_dir, OPT_RESET_SETTINGS,
                              &rr) == 0);
    assert(rr.errors == 0 && rr.deleted_files >= 12);
    assert(!path_exists(root, "musicOS/data/audio.conf"));
    assert(!path_exists(root, "musicOS/data/power.conf"));
    assert(!path_exists(root, "musicOS/data/theme.conf"));
    assert(!path_exists(root, "musicOS/data/volume.conf"));
    assert(!path_exists(root, "musicOS/data/volume_cal_hp.conf"));
    assert(!path_exists(root, "musicOS/data/frontends/shell.json"));
    assert(!path_exists(root, "musicOS/data/bluetooth/AA:BB:CC:DD:EE:FF/info"));
    assert(!path_exists(root, "musicOS/data/web/tokens.json"));
    assert(!path_exists(root, "musicOS/data/wifi/prefs.json"));
    assert(!path_exists(root, "musicOS/data/wifi/wpa_supplicant.conf"));
    assert(!path_exists(root, "musicOS/data/eq/current.conf"));
    assert(!path_exists(root, "musicOS/data/eq/profiles/hd800.conf"));
    assert_protected_intact(root, ext_file);

    OptUsage u4;
    assert(opt_state_scan_at(root, data_dir, addons_dir, &u4) == 0);
    assert(u4.cache_bytes == 0);
    assert(u4.library_bytes == 0);
    assert(u4.addons_bytes == 0);
    assert(u4.settings_bytes == 0);
    assert(u4.firmware_bytes == u0.firmware_bytes);
    assert(u4.system_bytes == u0.system_bytes);

    /* 7. Resetting guard flag works. */
    assert(opt_state_is_resetting() == 0);
    opt_state_mark_resetting();
    assert(opt_state_is_resetting() == 1);

    rm_rf_tmp(root);
    rm_rf_tmp(ext_dir);
    printf("opt_reset_test: OK\n");
    return 0;
}
