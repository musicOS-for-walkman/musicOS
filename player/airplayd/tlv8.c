/* airplayd/tlv8.c - HomeKit Pairing TLV8 codec. */
#include "airplayd/tlv8.h"

#include <stdlib.h>
#include <string.h>

void tlv_buf_init(TlvBuf *b) {
    memset(b, 0, sizeof(*b));
}

void tlv_buf_free(TlvBuf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static int tlv_reserve(TlvBuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return 0;
    size_t ncap = b->cap ? b->cap * 2 : 256;
    while (ncap < b->len + extra) ncap *= 2;
    uint8_t *p = realloc(b->data, ncap);
    if (!p) return -1;
    b->data = p;
    b->cap = ncap;
    return 0;
}

int tlv_put(TlvBuf *b, uint8_t type, const uint8_t *val, size_t len) {
    if (len == 0) {
        if (tlv_reserve(b, 2) != 0) return -1;
        b->data[b->len++] = type;
        b->data[b->len++] = 0;
        return 0;
    }
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > 255) chunk = 255;
        if (tlv_reserve(b, 2 + chunk) != 0) return -1;
        b->data[b->len++] = type;
        b->data[b->len++] = (uint8_t)chunk;
        memcpy(b->data + b->len, val + off, chunk);
        b->len += chunk;
        off += chunk;
    }
    return 0;
}

int tlv_put_u8(TlvBuf *b, uint8_t type, uint8_t v) {
    return tlv_put(b, type, &v, 1);
}

int tlv_put_u32_le(TlvBuf *b, uint8_t type, uint32_t v) {
    uint8_t tmp[4] = {
        (uint8_t)(v & 0xFF),
        (uint8_t)((v >> 8) & 0xFF),
        (uint8_t)((v >> 16) & 0xFF),
        (uint8_t)((v >> 24) & 0xFF),
    };
    return tlv_put(b, type, tmp, 4);
}

int tlv_get(const uint8_t *buf, size_t len, uint8_t type,
            uint8_t *out, size_t cap) {
    size_t off = 0;
    size_t total = 0;
    int found = 0;
    while (off + 2 <= len) {
        uint8_t t = buf[off];
        uint8_t l = buf[off + 1];
        off += 2;
        if (off + l > len) return -1;
        if (t == type) {
            if (total + l > cap) return -1;
            if (l > 0) memcpy(out + total, buf + off, l);
            total += l;
            found = 1;
        } else if (found) {
            break;
        }
        off += l;
    }
    return found ? (int)total : -1;
}

int tlv_get_u8(const uint8_t *buf, size_t len, uint8_t type, uint8_t *out) {
    uint8_t v = 0;
    int n = tlv_get(buf, len, type, &v, 1);
    if (n != 1) return -1;
    *out = v;
    return 0;
}
