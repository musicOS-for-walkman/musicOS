/* nvp.c - read-only view of the Sony NVP partition (p22).
 *
 * The NVP driver exposes named nodes under /dev/icx_nvp/NNN; this file only
 * reads the handful that are useful in Settings.  It never writes NVP and it
 * never shows key material: the KAS is matched against the known public
 * per-model hashes and only the model label is returned.
 */
#include "frontends/lvgl/settings/internal.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define NVP_NODE_MID 7
#define NVP_NODE_PCD 8
#define NVP_NODE_SER 9
#define NVP_NODE_KAS 11
#define NVP_NODE_SHP 12
#define NVP_NODE_BPR 19
#define NVP_NODE_FPI 33
#define NVP_NODE_CLV 68

static void set_unknown(char *dst, size_t cap) {
    snprintf(dst, cap, "%s", TR(STR_UNKNOWN));
}

static int node_read(int node, void *buf, size_t cap) {
    char path[32];
    snprintf(path, sizeof(path), "/dev/icx_nvp/%03d", node);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, cap);
    close(fd);
    if (n < 0) return -1;
    return (int)n;
}

/* Copy a printable, NUL-terminated string; NVP strings are padded with NULs
 * (and occasionally 0xff), and factory text uses CRLF. */
static void copy_string(char *dst, size_t cap, const unsigned char *src,
                        size_t len) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < cap; i++) {
        unsigned char c = src[i];
        if (c == 0) break;
        if (c == 0xff) continue;
        if (c == '\r' || c == '\n') break;
        if (c < 0x20 || c == 0x7f) continue;
        dst[o++] = (char)c;
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = 0;
    if (o == 0) set_unknown(dst, cap);
}

static uint32_t le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static const char *model_name(uint32_t id) {
    switch (id) {
    case 0x23000004:
    case 0x23000006:
    case 0x23000007:
        return TR(STR_SET_NVP_MODEL_ZX300);
    case 0x21000008:
        return "NW-WM1Z";
    case 0x25000001:
    case 0x25000002:
    case 0x25000004:
        return "NW-A50";
    case 0x24000001:
    case 0x24000002:
    case 0x24000004:
        return "NW-A40";
    case 0x22000001:
    case 0x22000002:
        return "NW-A30";
    case 0x1d000001:
        return "NW-A20";
    case 0x26000008:
        return "DMP-Z1";
    default:
        return NULL;
    }
}

static const char *region_name(uint32_t code) {
    switch (code) {
    case 0x00000000: return "J";
    case 0x00000001: return "U";
    case 0x00000101: return "U2";
    case 0x00000201: return "U3";
    case 0x00000301: return "CA";
    case 0x00000002: return "CEV";
    case 0x00000102: return "CE7";
    case 0x00000003: return "CEW";
    case 0x00000103: return "CEW2";
    case 0x00000004: return "CN";
    case 0x00000005: return "KR";
    case 0x00000203: return "KR3";
    case 0x00000006: return "E";
    case 0x00000206: return "E2";
    case 0x00000306: return "MX3";
    case 0x00000007: return "TW";
    default: return NULL;
    }
}

static const char *kas_profile(const char *kas) {
    static const struct {
        const char *prefix;
        const char *name;
    } table[] = {
        { "3ab5bbcb", "ZX300" },
        { "e8d171a5", "WM1A" },
        { "2b07114f", "WM1Z" },
        { "dd49de9d", "A50" },
        { "37af6a31", "A50Z" },
        { "a0d2b131", "A40" },
        { "c40d91e7", "A30" },
        { "d91a61c7", "A20" },
        { "2572f4a7", "A10" },
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        if (!strncasecmp(kas, table[i].prefix, 8)) return table[i].name;
    return NULL;
}

#ifndef MUSICOS_HOST
static int field_from_buf(const unsigned char *buf, size_t len,
                          const char *key, char *out, size_t cap) {
    size_t k = strlen(key);
    if (k == 0 || k >= len) return 0;
    for (size_t i = 0; i + k < len; i++) {
        if (memcmp(buf + i, key, k) != 0) continue;
        size_t j = i + k, o = 0;
        while (j < len && buf[j] != '\r' && buf[j] != '\n' && o + 1 < cap) {
            unsigned char c = buf[j++];
            if (c >= 0x20 && c < 0x7f) out[o++] = (char)c;
        }
        while (o > 0 && out[o - 1] == ' ') o--;
        out[o] = 0;
        return o > 0;
    }
    return 0;
}

/* The factory text (PWB_ID/PDM_ID/TRACEABILITY_DATE) is not a named CLI node
 * on this platform.  It lives in the ship-info area of the NVP image; read a
 * bounded prefix of p22 and pick the three fields out.  This is diagnostic
 * only: if the layout moves, the fields simply stay "未知". */
static void read_factory_text(SettingsNvpInfo *out) {
    const size_t cap = 2 * 1024 * 1024;
    int fd = open("/dev/block/mmcblk0p22", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    unsigned char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        return;
    }
    size_t got = 0;
    while (got < cap) {
        ssize_t n = read(fd, buf + got, cap - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got > 0) {
        field_from_buf(buf, got, "PWB_ID=", out->pwb, sizeof(out->pwb));
        field_from_buf(buf, got, "PDM_ID=", out->pdm, sizeof(out->pdm));
        field_from_buf(buf, got, "TRACEABILITY_DATE=", out->mfg_date,
                       sizeof(out->mfg_date));
    }
    free(buf);
}
#endif

static void set_defaults(SettingsNvpInfo *out) {
    memset(out, 0, sizeof(*out));
    set_unknown(out->serial, sizeof(out->serial));
    set_unknown(out->model_id, sizeof(out->model_id));
    set_unknown(out->model_name, sizeof(out->model_name));
    set_unknown(out->product, sizeof(out->product));
    set_unknown(out->pcd, sizeof(out->pcd));
    set_unknown(out->region, sizeof(out->region));
    set_unknown(out->color, sizeof(out->color));
    set_unknown(out->pwb, sizeof(out->pwb));
    set_unknown(out->pdm, sizeof(out->pdm));
    set_unknown(out->mfg_date, sizeof(out->mfg_date));
    set_unknown(out->kas_profile, sizeof(out->kas_profile));
    set_unknown(out->bt_mac, sizeof(out->bt_mac));
}

#ifndef MUSICOS_HOST
/* Fast subset: identity/region only.  About calls this; the 2 MB factory-text
 * scan and the key/MAC reads happen only when the user opens 设备详情. */
static void read_basic(SettingsNvpInfo *out) {
    unsigned char b[128];
    int n;

    n = node_read(NVP_NODE_SER, b, sizeof(b));
    if (n > 0) {
        copy_string(out->serial, sizeof(out->serial), b, (size_t)n);
        out->available = 1;
    }

    n = node_read(NVP_NODE_PCD, b, sizeof(b));
    if (n > 0) {
        copy_string(out->pcd, sizeof(out->pcd), b, (size_t)n);
        out->available = 1;
    }

    n = node_read(NVP_NODE_FPI, b, sizeof(b));
    if (n > 0) {
        copy_string(out->product, sizeof(out->product), b, (size_t)n);
        out->available = 1;
    }

    n = node_read(NVP_NODE_MID, b, sizeof(b));
    if (n >= 4) {
        uint32_t id = le32(b);
        snprintf(out->model_id, sizeof(out->model_id), "0x%08X", id);
        const char *name = model_name(id);
        if (name) snprintf(out->model_name, sizeof(out->model_name), "%s", name);
        out->available = 1;
    }

    n = node_read(NVP_NODE_SHP, b, sizeof(b));
    if (n >= 4) {
        uint32_t code = le32(b);
        const char *name = region_name(code);
        if (name)
            snprintf(out->region, sizeof(out->region), "%s (0x%08X)", name, code);
        else
            snprintf(out->region, sizeof(out->region), "0x%08X", code);
        out->available = 1;
    }

    n = node_read(NVP_NODE_CLV, b, sizeof(b));
    if (n >= 4) {
        uint32_t code = le32(b);
        if (code == 0xFFFFFFFFu)
            snprintf(out->color, sizeof(out->color), "%s", TR(STR_SET_NVP_UNSET));
        else
            snprintf(out->color, sizeof(out->color), "0x%08X", code);
        out->available = 1;
    }
}
#endif

void nvp_read_info(SettingsNvpInfo *out) {
    if (!out) return;
    static SettingsNvpInfo cache;
    static int cached;
    static I18nLang cached_lang;
    if (cached && cached_lang == i18n_lang()) {
        *out = cache;
        return;
    }

    set_defaults(out);

#ifdef MUSICOS_HOST
    /* No NVP driver on the desktop.  MUSICOS_NVP_PREVIEW=1 fills a sample
     * record for layout/dump regression, matching the BT preview approach;
     * the device path never reads this. */
    const char *preview = getenv("MUSICOS_NVP_PREVIEW");
    if (preview && preview[0]) {
        out->available = 1;
        snprintf(out->serial, sizeof(out->serial), "%s", "5066281");
        snprintf(out->model_id, sizeof(out->model_id), "%s", "0x23000004");
        snprintf(out->model_name, sizeof(out->model_name), "%s", TR(STR_SET_NVP_MODEL_ZX300));
        snprintf(out->product, sizeof(out->product), "%s", "NW-ZX300A");
        snprintf(out->pcd, sizeof(out->pcd), "%s", "12345678");
        snprintf(out->region, sizeof(out->region), "%s", "CN (0x00000004)");
        snprintf(out->color, sizeof(out->color), "%s", TR(STR_SET_NVP_UNSET));
        snprintf(out->pwb, sizeof(out->pwb), "%s", "B85101T802");
        snprintf(out->pdm, sizeof(out->pdm), "%s", "5279405610552");
        snprintf(out->mfg_date, sizeof(out->mfg_date), "%s", "2018-05-16");
        snprintf(out->kas_profile, sizeof(out->kas_profile), "%s", "ZX300");
        snprintf(out->bt_mac, sizeof(out->bt_mac), "%s", "00:13:A9:**:**:XX");
    }
#else
    read_basic(out);
#endif

    if (out->available) {
        cache = *out;
        cached = 1;
        cached_lang = i18n_lang();
    }
}

void nvp_read_info_full(SettingsNvpInfo *out) {
    if (!out) return;
    static SettingsNvpInfo cache;
    static int cached;
    static I18nLang cached_lang;
    if (cached && cached_lang == i18n_lang()) {
        *out = cache;
        return;
    }

    nvp_read_info(out);
    if (!out->available) return;

#ifndef MUSICOS_HOST
    unsigned char b[128];
    int n = node_read(NVP_NODE_KAS, b, sizeof(b));
    if (n > 0) {
        char kas[80];
        copy_string(kas, sizeof(kas), b, (size_t)n);
        const char *profile = kas_profile(kas);
        if (profile)
            snprintf(out->kas_profile, sizeof(out->kas_profile), "%s", profile);
    }

    /* BT address: nvpinfo bda reads node 019; the first six bytes are the
     * controller address.  Mask the middle octets in the UI. */
    n = node_read(NVP_NODE_BPR, b, sizeof(b));
    if (n >= 6) {
        int all = 1;
        for (int i = 0; i < 6; i++)
            if (b[i] != 0 && b[i] != 0xff) all = 0;
        if (!all && !(b[0] & 1)) {
            snprintf(out->bt_mac, sizeof(out->bt_mac),
                     "%02X:%02X:%02X:**:**:XX",
                     b[0], b[1], b[2]);
        }
    }

    read_factory_text(out);
#endif

    cache = *out;
    cached = 1;
    cached_lang = i18n_lang();
}
