/* core/png_decode.c - see core/png_decode.h.
 *
 * Container-level PNG decoding on top of zlib's inflate.  Deliberately small:
 * the only consumer is album art (a handful of megabytes at most), so the
 * whole IDAT stream is concatenated and inflated with uncompress(), then the
 * rows are unfiltered in place.
 */
#define _GNU_SOURCE
#include "daemon/core/png_decode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define PNG_SIG_LEN 8
static const uint8_t k_sig[PNG_SIG_LEN] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a,
                                            0x1a, 0x0a };

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

/* Bytes per pixel used by the filter (ceil(bits per pixel / 8), at least 1). */
static int filter_bpp(int color_type, int depth) {
    int channels;
    switch (color_type) {
    case 0: channels = 1; break;   /* grey */
    case 2: channels = 3; break;   /* RGB */
    case 3: channels = 1; break;   /* palette index */
    case 4: channels = 2; break;   /* grey + alpha */
    case 6: channels = 4; break;   /* RGBA */
    default: return 0;
    }
    int bits = channels * depth;
    return (bits + 7) / 8 ? (bits + 7) / 8 : 1;
}

/* Reverse the per-row filter in place.  `prev` is the previous decoded row
 * (NULL on the first row); `bpp` is the filter pixel stride. */
static void unfilter_row(uint8_t *row, const uint8_t *prev, int rowbytes,
                         int bpp, int filter) {
    switch (filter) {
    case 0:                                             /* None */
        break;
    case 1:                                             /* Sub */
        for (int i = bpp; i < rowbytes; i++) row[i] = (uint8_t)(row[i] + row[i - bpp]);
        break;
    case 2:                                             /* Up */
        if (prev)
            for (int i = 0; i < rowbytes; i++) row[i] = (uint8_t)(row[i] + prev[i]);
        break;
    case 3:                                             /* Average */
        for (int i = 0; i < rowbytes; i++) {
            int left = i >= bpp ? row[i - bpp] : 0;
            int up = prev ? prev[i] : 0;
            row[i] = (uint8_t)(row[i] + ((left + up) >> 1));
        }
        break;
    case 4:                                             /* Paeth */
        for (int i = 0; i < rowbytes; i++) {
            int left = i >= bpp ? row[i - bpp] : 0;
            int up = prev ? prev[i] : 0;
            int ul = (prev && i >= bpp) ? prev[i - bpp] : 0;
            row[i] = (uint8_t)(row[i] + paeth(left, up, ul));
        }
        break;
    default:
        break;                                          /* unknown: leave raw */
    }
}

/* Raw sample value at `index` (no scaling).  Used for palette indices, where
 * the value IS the palette slot and any 0..255 grey expansion would corrupt
 * it (review: 4-bit palette index 1 became 17). */
static int sample_raw(const uint8_t *row, int index, int depth) {
    if (depth == 8) return row[index];
    if (depth == 16)
        return ((int)row[index * 2] << 8) | (int)row[index * 2 + 1];
    int per = 8 / depth;
    int shift = (per - 1 - (index % per)) * depth;
    return (row[index / per] >> shift) & ((1 << depth) - 1);
}

/* Expand one pixel of a packed row to 8-bit components.  `bits` is the source
 * sample width; values are scaled so 1/2/4-bit greys still span 0..255. */
static void sample_to_u8(const uint8_t *row, int index, int depth, int maxv,
                         int *out) {
    switch (depth) {
    case 16:
        out[0] = row[index * 2];
        break;
    case 8:
        out[0] = row[index];
        break;
    default: { /* 1/2/4-bit packed, MSB first */
        int per = 8 / depth;
        int byte = row[index / per];
        int shift = (per - 1 - (index % per)) * depth;
        int v = (byte >> shift) & (maxv);
        out[0] = (uint8_t)(v * 255 / maxv);
        break;
    }
    }
}

int png_decode_rgb(const uint8_t *data, size_t len, PngRgb *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!data || len < PNG_SIG_LEN + 8 || memcmp(data, k_sig, PNG_SIG_LEN) != 0)
        return -1;

    int w = 0, h = 0, depth = 0, color = -1, interlace = 0;
    uint8_t palette[256 * 3];
    memset(palette, 0, sizeof(palette));
    int have_palette = 0;
    int palette_n = 0;

    uint8_t *idat = NULL;
    size_t idat_len = 0, idat_cap = 0;

    size_t pos = PNG_SIG_LEN;
    int rc = -1;
    while (pos + 12 <= len) {   /* chunk header + CRC must be complete */
        uint32_t clen = be32(data + pos);
        const uint8_t *type = data + pos + 4;
        const uint8_t *body = data + pos + 8;
        if (clen > len - pos - 12) break;          /* truncated chunk */
        if (!memcmp(type, "IHDR", 4)) {
            if (clen < 13) break;
            w = (int)be32(body);
            h = (int)be32(body + 4);
            depth = body[8];
            color = body[9];
            interlace = body[12];
        } else if (!memcmp(type, "PLTE", 4)) {
            size_t n = clen < sizeof(palette) ? clen : sizeof(palette);
            memcpy(palette, body, n);
            palette_n = (int)(n / 3);
            have_palette = 1;
        } else if (!memcmp(type, "IDAT", 4)) {
            if (idat_len + clen > idat_cap) {
                size_t cap = idat_cap ? idat_cap : 65536;
                while (cap < idat_len + clen) cap *= 2;
                uint8_t *p = realloc(idat, cap);
                if (!p) goto done;
                idat = p;
                idat_cap = cap;
            }
            memcpy(idat + idat_len, body, clen);
            idat_len += clen;
        } else if (!memcmp(type, "IEND", 4)) {
            break;
        }
        pos += 12 + clen;
    }

    if (w <= 0 || h <= 0 || !idat || idat_len == 0) goto done;
    if (interlace) goto done;                       /* Adam7 not supported */
    if (color == 3 && !have_palette) goto done;

    int channels;
    switch (color) {
    case 0: channels = 1; break;
    case 2: channels = 3; break;
    case 3: channels = 1; break;
    case 4: channels = 2; break;
    case 6: channels = 4; break;
    default: goto done;
    }
    if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16)
        goto done;
    if ((color == 2 || color == 4 || color == 6) && depth < 8) goto done;
    /* Palette indices are 1/2/4/8-bit by spec; a 16-bit index would read past
     * the 256-entry table. */
    if (color == 3 && depth == 16) goto done;

    int bpp = filter_bpp(color, depth);
    if (bpp <= 0) goto done;
    /* Row stride in bytes, rounded up to whole bytes (packed bit depths). */
    long long stride_ll = ((long long)w * channels * depth + 7) / 8;
    if (stride_ll <= 0 || stride_ll > (1 << 24)) goto done;
    int stride = (int)stride_ll;
    long long raw_ll = (long long)h * (stride + 1);
    if (raw_ll <= 0 || raw_ll > (long long)1 << 30) goto done;
    /* The RGB buffer is w*h*3 bytes: on 32-bit ARMv7 that product itself can
     * wrap for a malformed (but otherwise self-consistent) IHDR, so bound it
     * in 64-bit before the malloc.  1<<28 pixels is already absurd for art. */
    long long rgb_ll = (long long)w * h * 3;
    if (rgb_ll <= 0 || rgb_ll > (long long)1 << 30) goto done;
    if ((long long)w * h > (long long)1 << 28) goto done;
    size_t raw_len = (size_t)raw_ll;
    size_t raw_need = (size_t)h * (size_t)(stride + 1);

    uint8_t *raw = malloc(raw_len);
    uint8_t *rgb = malloc((size_t)rgb_ll);
    if (!raw || !rgb) {
        free(raw);
        free(rgb);
        goto done;
    }
    /* zlib wants a uLongf; casting a size_t* to it is strict-aliasing UB under
     * -O3, so inflate through a real uLongf and compare sizes after. */
    uLongf dest_len = (uLongf)raw_len;
    if (uncompress(raw, &dest_len, idat, (uLong)idat_len) != Z_OK ||
        (size_t)dest_len < raw_need) {
        free(raw);
        free(rgb);
        goto done;
    }

    const int maxv = (1 << depth) - 1;
    for (int y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * (stride + 1) + 1;
        const uint8_t *prev = y ? raw + (size_t)(y - 1) * (stride + 1) + 1 : NULL;
        unfilter_row(row, prev, stride, bpp, raw[(size_t)y * (stride + 1)]);
        uint8_t *dst = rgb + (size_t)y * w * 3;
        for (int x = 0; x < w; x++) {
            int s[4] = { 0, 0, 0, 0 };
            switch (color) {
            case 0:
                sample_to_u8(row, x * channels, depth, maxv, s);
                dst[x * 3 + 0] = dst[x * 3 + 1] = dst[x * 3 + 2] = (uint8_t)s[0];
                break;
            case 2:
                for (int c = 0; c < 3; c++)
                    sample_to_u8(row, x * channels + c, depth, maxv, &s[c]);
                dst[x * 3 + 0] = (uint8_t)s[0];
                dst[x * 3 + 1] = (uint8_t)s[1];
                dst[x * 3 + 2] = (uint8_t)s[2];
                break;
            case 3: {
                /* Palette slot, not a grey level: no scaling.  An index past
                 * the PLTE entry count renders black instead of reading past
                 * the table. */
                int idx = sample_raw(row, x, depth);
                if (idx >= palette_n) {
                    dst[x * 3 + 0] = dst[x * 3 + 1] = dst[x * 3 + 2] = 0;
                } else {
                    dst[x * 3 + 0] = palette[idx * 3 + 0];
                    dst[x * 3 + 1] = palette[idx * 3 + 1];
                    dst[x * 3 + 2] = palette[idx * 3 + 2];
                }
                break;
            }
            case 4: {   /* grey + alpha: keep the grey */
                sample_to_u8(row, x * 2, depth, maxv, s);
                dst[x * 3 + 0] = dst[x * 3 + 1] = dst[x * 3 + 2] = (uint8_t)s[0];
                break;
            }
            case 6:     /* RGBA: drop alpha */
                for (int c = 0; c < 3; c++)
                    sample_to_u8(row, x * 4 + c, depth, maxv, &s[c]);
                dst[x * 3 + 0] = (uint8_t)s[0];
                dst[x * 3 + 1] = (uint8_t)s[1];
                dst[x * 3 + 2] = (uint8_t)s[2];
                break;
            default:
                break;
            }
        }
    }
    free(raw);

    out->rgb = rgb;
    out->width = w;
    out->height = h;
    rc = 0;

done:
    free(idat);
    return rc;
}

int png_decode_file(const char *path, PngRgb *out) {
    if (!path || !out) return -1;
    memset(out, 0, sizeof(*out));
    FILE *f = fopen(path, "rbe");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long size = ftell(f);
    if (size <= 0 || size > (64 << 20) || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    uint8_t *buf = malloc((size_t)size);
    if (!buf) {
        fclose(f);
        return -1;
    }
    size_t n = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (n != (size_t)size) {
        free(buf);
        return -1;
    }
    int rc = png_decode_rgb(buf, n, out);
    free(buf);
    return rc;
}

void png_rgb_free(PngRgb *img) {
    if (!img) return;
    free(img->rgb);
    memset(img, 0, sizeof(*img));
}
