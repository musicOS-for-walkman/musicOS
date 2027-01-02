/* shared/device_identity.c - see device_identity.h. */
#include "shared/device_identity.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define DEFAULT_RELEASE_PATH "/etc/musicos-release"
#define DEFAULT_NVP_DIR      "/dev/icx_nvp"

#define NVP_NODE_MID 7
#define NVP_NODE_KAS 11
#define NVP_NODE_FPI 33

static void set_pair(char *target, size_t tcap, char *label, size_t lcap,
                     const char *t, const char *l) {
    snprintf(target, tcap, "%s", t);
    snprintf(label, lcap, "%s", l);
}

static int read_nvp_node(const char *nvp_dir, int node,
                         unsigned char *buf, size_t cap) {
    char path[256];
    snprintf(path, sizeof(path), "%s/%03d", nvp_dir, node);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, cap);
    close(fd);
    return n > 0 ? (int)n : -1;
}

static void copy_nvp_string(char *dst, size_t cap,
                            const unsigned char *src, size_t len) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < cap; i++) {
        unsigned char c = src[i];
        if (c == 0 || c == '\r' || c == '\n') break;
        if (c == 0xff || c < 0x20 || c == 0x7f) continue;
        dst[o++] = (char)c;
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = '\0';
}

static uint32_t le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int map_fpi(const char *fpi, char *target, size_t tcap,
                   char *label, size_t lcap) {
    if (!strcasecmp(fpi, "NW-ZX300A")) {
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300A");
        return 1;
    }
    if (!strcasecmp(fpi, "NW-ZX300")) {
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300");
        return 1;
    }
    if (!strcasecmp(fpi, "NW-WM1A")) {
        set_pair(target, tcap, label, lcap, "wm1a", "NW-WM1A");
        return 1;
    }
    if (!strcasecmp(fpi, "NW-WM1Z")) {
        set_pair(target, tcap, label, lcap, "wm1z", "NW-WM1Z");
        return 1;
    }
    return 0;
}

static int map_kas(const char *kas, char *target, size_t tcap,
                   char *label, size_t lcap) {
    if (strlen(kas) < 8) return 0;
    if (!strncasecmp(kas, "3ab5bbcb", 8)) {
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300");
        return 1;
    }
    if (!strncasecmp(kas, "e8d171a5", 8)) {
        set_pair(target, tcap, label, lcap, "wm1a", "NW-WM1A");
        return 1;
    }
    if (!strncasecmp(kas, "2b07114f", 8)) {
        set_pair(target, tcap, label, lcap, "wm1z", "NW-WM1Z");
        return 1;
    }
    return 0;
}

static int map_mid(uint32_t id, char *target, size_t tcap,
                   char *label, size_t lcap) {
    switch (id) {
    case 0x23000004u:
    case 0x23000006u:
    case 0x23000007u:
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300");
        return 1;
    case 0x21000008u:
        set_pair(target, tcap, label, lcap, "wm1z", "NW-WM1Z");
        return 1;
    default:
        return 0;
    }
}

static void detect_hardware(const char *nvp_dir, char *target, size_t tcap,
                            char *label, size_t lcap) {
    unsigned char buf[128];
    char s[80];
    int n = read_nvp_node(nvp_dir, NVP_NODE_FPI, buf, sizeof(buf));
    if (n > 0) {
        copy_nvp_string(s, sizeof(s), buf, (size_t)n);
        if (map_fpi(s, target, tcap, label, lcap)) return;
    }
    n = read_nvp_node(nvp_dir, NVP_NODE_KAS, buf, sizeof(buf));
    if (n > 0) {
        copy_nvp_string(s, sizeof(s), buf, (size_t)n);
        if (map_kas(s, target, tcap, label, lcap)) return;
    }
    n = read_nvp_node(nvp_dir, NVP_NODE_MID, buf, sizeof(buf));
    if (n >= 4) {
        (void)map_mid(le32(buf), target, tcap, label, lcap);
    }
}

static int map_release_device(const char *v, char *target, size_t tcap,
                              char *label, size_t lcap) {
    if (!strcasecmp(v, "zx300a") || !strcasecmp(v, "zx300") ||
        !strcasecmp(v, "nw-zx300a") || !strcasecmp(v, "nw-zx300")) {
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300A");
        return 1;
    }
    if (!strcasecmp(v, "wm1a") || !strcasecmp(v, "nw-wm1a")) {
        set_pair(target, tcap, label, lcap, "wm1a", "NW-WM1A");
        return 1;
    }
    if (!strcasecmp(v, "wm1z") || !strcasecmp(v, "nw-wm1z")) {
        set_pair(target, tcap, label, lcap, "wm1z", "NW-WM1Z");
        return 1;
    }
    return 0;
}

static int map_release_board(const char *v, char *target, size_t tcap,
                             char *label, size_t lcap) {
    if (strstr(v, "WM1Z")) {
        set_pair(target, tcap, label, lcap, "wm1z", "NW-WM1Z");
        return 1;
    }
    if (strstr(v, "WM1A")) {
        set_pair(target, tcap, label, lcap, "wm1a", "NW-WM1A");
        return 1;
    }
    if (strstr(v, "ZX300A")) {
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300A");
        return 1;
    }
    if (strstr(v, "ZX300")) {
        set_pair(target, tcap, label, lcap, "zx300a", "NW-ZX300");
        return 1;
    }
    return 0;
}

static void detect_image(const char *release_path, char *target, size_t tcap,
                         char *label, size_t lcap) {
    FILE *f = fopen(release_path, "r");
    if (!f) return;
    char dev_target[16] = "", dev_label[32] = "";
    char brd_target[16] = "", brd_label[32] = "";
    int has_dev = 0, has_brd = 0;
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        if (n == sizeof(line) - 1 && line[n - 1] != '\n') {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
        }
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' ||
                         line[n - 1] == ' ' || line[n - 1] == '\t'))
            line[--n] = '\0';
        if (!strncmp(line, "device=", 7)) {
            const char *v = line + 7;
            if (*v == '"' || *v == '\'') {
                char q = *v++;
                if (n > 8 && line[n - 1] == q) line[--n] = '\0';
            }
            has_dev = map_release_device(v, dev_target, sizeof(dev_target),
                                         dev_label, sizeof(dev_label));
        } else if (!strncmp(line, "board=", 6)) {
            has_brd = map_release_board(line + 6, brd_target, sizeof(brd_target),
                                        brd_label, sizeof(brd_label));
        }
    }
    fclose(f);
    if (has_dev) {
        set_pair(target, tcap, label, lcap, dev_target, dev_label);
    } else if (has_brd) {
        set_pair(target, tcap, label, lcap, brd_target, brd_label);
    }
}

void device_identity_check_paths(const char *release_path,
                                 const char *nvp_dir,
                                 DeviceIdentityCheck *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    const char *rel = (release_path && release_path[0]) ? release_path
                                                        : DEFAULT_RELEASE_PATH;
    const char *nvp = (nvp_dir && nvp_dir[0]) ? nvp_dir : DEFAULT_NVP_DIR;
    detect_hardware(nvp, out->hw_target, sizeof(out->hw_target),
                    out->hw_label, sizeof(out->hw_label));
    detect_image(rel, out->image_target, sizeof(out->image_target),
                 out->image_label, sizeof(out->image_label));
    if (out->hw_target[0] && out->image_target[0] &&
        strcmp(out->hw_target, out->image_target) != 0) {
        out->mismatch = 1;
    }
}

void device_identity_check(DeviceIdentityCheck *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
#if defined(MUSICOS_HOST) || defined(MUSICOS_WASM)
    const char *preview = getenv("MUSICOS_DEVICE_MISMATCH_PREVIEW");
    if (preview && preview[0]) {
        out->mismatch = 1;
        set_pair(out->hw_target, sizeof(out->hw_target),
                 out->hw_label, sizeof(out->hw_label), "wm1z", "NW-WM1Z");
        set_pair(out->image_target, sizeof(out->image_target),
                 out->image_label, sizeof(out->image_label), "wm1a", "NW-WM1A");
    }
#else
    device_identity_check_paths(NULL, NULL, out);
#endif
}
