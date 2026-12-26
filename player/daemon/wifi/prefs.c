/* wifi/prefs.c - persistence, PBKDF2-HMAC-SHA1 PSK hashing, and scan parser.
 *
 * Kept hardware-free so the same file compiles on both device and host/wasm
 * and can be unit-tested directly without /dev/wmtWifi or wpa_supplicant.
 */
#define _GNU_SOURCE
#include "daemon/wifi/private.h"

#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"
#include "shared/wire/json.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

const char *wifi_state_name(WifiState state) {
    switch (state) {
    case WIFI_STATE_OFF:          return "off";
    case WIFI_STATE_STARTING:     return "starting";
    case WIFI_STATE_DISCONNECTED: return "disconnected";
    case WIFI_STATE_SCANNING:     return "scanning";
    case WIFI_STATE_CONNECTING:   return "connecting";
    case WIFI_STATE_OBTAINING_IP: return "obtaining_ip";
    case WIFI_STATE_CONNECTED:    return "connected";
    case WIFI_STATE_ERROR:        return "error";
    }
    return "off";
}

const char *wifi_security_name(WifiSecurity sec) {
    switch (sec) {
    case WIFI_SEC_OPEN:      return "open";
    case WIFI_SEC_WEP:       return "wep";
    case WIFI_SEC_WPA_PSK:   return "wpa_psk";
    case WIFI_SEC_WPA2_PSK:  return "wpa2_psk";
    case WIFI_SEC_WPA2_WPA3: return "wpa2_wpa3";
    case WIFI_SEC_WPA3_ONLY: return "wpa3_only";
    case WIFI_SEC_EAP:       return "eap";
    }
    return "open";
}

int wifi_ssid_valid(const char *ssid) {
    if (!ssid || !ssid[0]) return 0;
    size_t n = strlen(ssid);
    if (n > 32) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)ssid[i];
        if (c < 0x20 || c == 0x7f) return 0;
    }
    return 1;
}

static void wifi_dir_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/wifi", music_config_dir());
}

void wifi_prefs_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/wifi/prefs.json", music_config_dir());
}

void wifi_wpa_conf_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/wifi/wpa_supplicant.conf", music_config_dir());
}

void wifi_prefs_load(WifiPrefs *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    char path[256];
    wifi_prefs_path(path, sizeof(path));
    char buf[512];
    int n = fsutil_read_text(path, buf, sizeof(buf));
    if (n <= 0) return;
    JsonVal arena[32];
    JsonVal *root = json_parse(buf, (size_t)n, arena, 32);
    if (!root) return;
    out->enabled = (int)json_int_or(json_get(root, "enabled"), 0) ? 1 : 0;
    out->keep_awake = (int)json_int_or(json_get(root, "keep_awake"), 0) ? 1 : 0;
    out->ssh_enabled = (int)json_int_or(json_get(root, "ssh_enabled"), 0) ? 1 : 0;
}

int wifi_prefs_save(const WifiPrefs *prefs) {
    if (!prefs) return -1;
    char dir[256], path[256];
    wifi_dir_path(dir, sizeof(dir));
    if (fsutil_mkdir_p(dir) != 0) return -1;
    chmod(dir, 0700);
    wifi_prefs_path(path, sizeof(path));
    int rc = fsutil_write_atomic_fmt(
        path,
        "{\"enabled\":%d,\"keep_awake\":%d,\"ssh_enabled\":%d}\n",
        prefs->enabled ? 1 : 0,
        prefs->keep_awake ? 1 : 0,
        prefs->ssh_enabled ? 1 : 0);
    if (rc == 0) chmod(path, 0600);
    return rc;
}

int wifi_ensure_wpa_conf(void) {
    char dir[256], path[256];
    wifi_dir_path(dir, sizeof(dir));
    if (fsutil_mkdir_p(dir) != 0) return -1;
    chmod(dir, 0700);
    wifi_wpa_conf_path(path, sizeof(path));
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) {
        chmod(path, 0600);
        return 0;
    }
    const char *base =
        "ctrl_interface=/run/wpa_supplicant\n"
        "update_config=1\n";
    if (fsutil_write_atomic(path, base, strlen(base)) != 0) return -1;
    chmod(path, 0600);
    return 0;
}

/* ---- self-contained SHA-1 / HMAC-SHA1 / PBKDF2-SHA1 (IEEE 802.11i) ---- */

typedef struct {
    uint32_t h[5];
    uint64_t len;
    uint8_t buf[64];
    size_t used;
} Sha1Ctx;

static uint32_t rol32(uint32_t x, unsigned n) {
    return (x << n) | (x >> (32u - n));
}

static void sha1_block(Sha1Ctx *c, const uint8_t b[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) |
               ((uint32_t)b[i * 4 + 2] << 8) | (uint32_t)b[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = c->h[0], b0 = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b0 & cc) | ((~b0) & d); k = 0x5A827999u; }
        else if (i < 40) { f = b0 ^ cc ^ d;             k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b0 & cc) | (b0 & d) | (cc & d); k = 0x8F1BBCDCu; }
        else             { f = b0 ^ cc ^ d;             k = 0xCA62C1D6u; }
        uint32_t t = rol32(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol32(b0, 30); b0 = a; a = t;
    }
    c->h[0] += a; c->h[1] += b0; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_init(Sha1Ctx *c) {
    c->h[0] = 0x67452301u; c->h[1] = 0xEFCDAB89u; c->h[2] = 0x98BADCFEu;
    c->h[3] = 0x10325476u; c->h[4] = 0xC3D2E1F0u;
    c->len = 0; c->used = 0;
}

static void sha1_update(Sha1Ctx *c, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    c->len += n;
    while (n > 0) {
        size_t take = 64 - c->used;
        if (take > n) take = n;
        memcpy(c->buf + c->used, p, take);
        c->used += take; p += take; n -= take;
        if (c->used == 64) { sha1_block(c, c->buf); c->used = 0; }
    }
}

static void sha1_final(Sha1Ctx *c, uint8_t out[20]) {
    uint64_t bits = c->len * 8u;
    uint8_t pad = 0x80;
    sha1_update(c, &pad, 1);
    uint8_t zero = 0;
    while (c->used != 56) sha1_update(c, &zero, 1);
    uint8_t be[8];
    for (int i = 0; i < 8; i++) be[i] = (uint8_t)(bits >> (56 - i * 8));
    sha1_update(c, be, 8);
    for (int i = 0; i < 5; i++) {
        out[i * 4]     = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(c->h[i]);
    }
}

static void hmac_sha1(const uint8_t *key, size_t klen,
                      const uint8_t *msg, size_t mlen, uint8_t out[20]) {
    uint8_t kblk[64];
    memset(kblk, 0, sizeof(kblk));
    if (klen > 64) {
        Sha1Ctx kc; sha1_init(&kc); sha1_update(&kc, key, klen);
        sha1_final(&kc, kblk);
    } else {
        memcpy(kblk, key, klen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = kblk[i] ^ 0x36u; opad[i] = kblk[i] ^ 0x5cu; }
    Sha1Ctx ic; sha1_init(&ic); sha1_update(&ic, ipad, 64); sha1_update(&ic, msg, mlen);
    uint8_t inner[20]; sha1_final(&ic, inner);
    Sha1Ctx oc; sha1_init(&oc); sha1_update(&oc, opad, 64); sha1_update(&oc, inner, 20);
    sha1_final(&oc, out);
}

int wifi_pbkdf2_psk_hex(const char *ssid, const char *passphrase,
                        char out_hex[65]) {
    if (!ssid || !passphrase || !out_hex) return -1;
    size_t slen = strlen(ssid), plen = strlen(passphrase);
    if (slen == 0 || slen > 32) return -1;
    /* Already a 64-hex raw PSK? */
    if (plen == 64) {
        int all_hex = 1;
        for (size_t i = 0; i < 64; i++)
            if (!isxdigit((unsigned char)passphrase[i])) { all_hex = 0; break; }
        if (all_hex) {
            for (size_t i = 0; i < 64; i++)
                out_hex[i] = (char)tolower((unsigned char)passphrase[i]);
            out_hex[64] = '\0';
            return 0;
        }
    }
    if (plen < 8 || plen > 63) return -1;
    uint8_t salt[36];
    memcpy(salt, ssid, slen);
    uint8_t dk[40];
    for (uint32_t blk = 1; blk <= 2; blk++) {
        salt[slen]     = (uint8_t)(blk >> 24);
        salt[slen + 1] = (uint8_t)(blk >> 16);
        salt[slen + 2] = (uint8_t)(blk >> 8);
        salt[slen + 3] = (uint8_t)(blk);
        uint8_t u[20], t[20];
        hmac_sha1((const uint8_t *)passphrase, plen, salt, slen + 4, u);
        memcpy(t, u, 20);
        for (int iter = 1; iter < 4096; iter++) {
            hmac_sha1((const uint8_t *)passphrase, plen, u, 20, u);
            for (int j = 0; j < 20; j++) t[j] ^= u[j];
        }
        memcpy(dk + (blk - 1) * 20, t, 20);
    }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2]     = hex[dk[i] >> 4];
        out_hex[i * 2 + 1] = hex[dk[i] & 0x0f];
    }
    out_hex[64] = '\0';
    return 0;
}

/* ---- wpa_supplicant SCAN_RESULTS parser ------------------------------- */

static WifiSecurity parse_flags(const char *flags, int *supported) {
    int has_eap  = strstr(flags, "EAP") != NULL;
    int has_sae  = strstr(flags, "SAE") != NULL;
    int has_wpa2 = strstr(flags, "WPA2-PSK") != NULL;
    int has_wpa  = strstr(flags, "WPA-PSK") != NULL;
    int has_wep  = strstr(flags, "WEP") != NULL;
    if (has_eap) { *supported = 0; return WIFI_SEC_EAP; }
    if (has_wpa2 && has_sae) { *supported = 1; return WIFI_SEC_WPA2_WPA3; }
    if (has_sae && !has_wpa2 && !has_wpa) { *supported = 0; return WIFI_SEC_WPA3_ONLY; }
    if (has_wpa2) { *supported = 1; return WIFI_SEC_WPA2_PSK; }
    if (has_wpa)  { *supported = 1; return WIFI_SEC_WPA_PSK; }
    if (has_wep)  { *supported = 1; return WIFI_SEC_WEP; }
    *supported = 1;
    return WIFI_SEC_OPEN;
}

static int ssid_is_saved(const char *ssid, const WifiSavedNetwork *saved,
                         int saved_count) {
    for (int i = 0; i < saved_count; i++)
        if (strcmp(saved[i].ssid, ssid) == 0) return 1;
    return 0;
}

static int cmp_net_desc(const void *a, const void *b) {
    const WifiNetwork *x = (const WifiNetwork *)a;
    const WifiNetwork *y = (const WifiNetwork *)b;
    if (x->connected != y->connected) return y->connected - x->connected;
    if (x->supported != y->supported) return y->supported - x->supported;
    if (x->saved != y->saved) return y->saved - x->saved;
    if (x->rssi != y->rssi) return y->rssi - x->rssi;
    return strcmp(x->ssid, y->ssid);
}

/* Unescape \xHH and \\ sequences emitted by wpa_supplicant SCAN_RESULTS. */
static void unescape_ssid(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; ) {
        if (in[i] == '\\' && in[i + 1] == 'x' &&
            isxdigit((unsigned char)in[i + 2]) &&
            isxdigit((unsigned char)in[i + 3])) {
            char hx[3] = { in[i + 2], in[i + 3], 0 };
            out[o++] = (char)strtol(hx, NULL, 16);
            i += 4;
        } else if (in[i] == '\\' && in[i + 1]) {
            out[o++] = in[i + 1];
            i += 2;
        } else {
            out[o++] = in[i++];
        }
    }
    out[o] = '\0';
}

int wifi_parse_scan_results(const char *raw, const WifiSavedNetwork *saved,
                            int saved_count, const char *connected_ssid,
                            WifiNetwork *out, int cap) {
    if (!raw || !out || cap <= 0) return 0;
    int count = 0;
    const char *p = raw;
    /* Skip header line ("bssid / frequency / signal level / flags / ssid") */
    const char *nl = strchr(p, '\n');
    if (nl && strncmp(p, "bssid", 5) == 0) p = nl + 1;

    while (*p) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > 0 && len < 512) {
            char line[512];
            memcpy(line, p, len);
            line[len] = '\0';
            if (len > 0 && line[len - 1] == '\r') line[len - 1] = '\0';
            char *f1 = strchr(line, '\t');
            char *f2 = f1 ? strchr(f1 + 1, '\t') : NULL;
            char *f3 = f2 ? strchr(f2 + 1, '\t') : NULL;
            char *f4 = f3 ? strchr(f3 + 1, '\t') : NULL;
            if (f1 && f2 && f3 && f4) {
                *f1 = *f2 = *f3 = *f4 = '\0';
                char ssid[WIFI_SSID_LEN];
                unescape_ssid(f4 + 1, ssid, sizeof(ssid));
                if (ssid[0]) {
                    int freq = atoi(f1 + 1);
                    int rssi = atoi(f2 + 1);
                    int sup = 0;
                    WifiSecurity sec = parse_flags(f3 + 1, &sup);
                    /* Deduplicate by SSID keeping strongest RSSI. */
                    int idx = -1;
                    for (int i = 0; i < count; i++) {
                        if (strcmp(out[i].ssid, ssid) == 0) { idx = i; break; }
                    }
                    if (idx >= 0) {
                        if (rssi > out[idx].rssi) {
                            snprintf(out[idx].bssid, sizeof(out[idx].bssid), "%.17s", line);
                            out[idx].freq_mhz = freq;
                            out[idx].rssi = rssi;
                            out[idx].security = sec;
                            out[idx].supported = sup;
                        }
                    } else if (count < cap) {
                        WifiNetwork *n = &out[count++];
                        memset(n, 0, sizeof(*n));
                        snprintf(n->ssid, sizeof(n->ssid), "%s", ssid);
                        snprintf(n->bssid, sizeof(n->bssid), "%.17s", line);
                        n->freq_mhz = freq;
                        n->rssi = rssi;
                        n->security = sec;
                        n->supported = sup;
                        n->saved = ssid_is_saved(ssid, saved, saved_count);
                        n->connected = (connected_ssid && connected_ssid[0] &&
                                        strcmp(ssid, connected_ssid) == 0) ? 1 : 0;
                    }
                }
            }
        }
        if (!end) break;
        p = end + 1;
    }
    if (count > 1) qsort(out, (size_t)count, sizeof(out[0]), cmp_net_desc);
    return count;
}
