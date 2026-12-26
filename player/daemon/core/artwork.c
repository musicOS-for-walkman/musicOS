/* core/artwork.c - see core/artwork.h.
 *
 * Moved out of the app layer by ADR-0098 Phase 1.  The pipeline is unchanged:
 * libjpeg does a DCT-scaled decode (2-4x the target, so a 3000 px cover is
 * never decoded at full size on the A7), then the image is centre-cropped to a
 * square and resampled with a separable Lanczos-3 filter.
 *
 * PNG is decoded by core/png_decode.c: a small zlib-based container decoder.
 * The previous LVGL LodePNG dependency is what made artwork unusable without
 * a screen, and the FFmpeg image path turned out not to exist in the wasm
 * dependency build (no decoder, no zlib), so PNG now has exactly one
 * implementation that runs on the device, the desktop host and wasm alike.
 */
#define _GNU_SOURCE
#include "daemon/core/artwork.h"

#include "daemon/core/png_decode.h"

#include <math.h>
#include <stdio.h>
#include <jpeglib.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#define LANCZOS_RADIUS 3.0
#define LANCZOS_PI 3.14159265358979323846

struct jerr {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
};

static void jerr_exit(j_common_ptr cinfo) {
    struct jerr *e = (struct jerr *)cinfo->err;
    longjmp(e->jb, 1);
}

/* One output sample's source window.  `w` points into the weight block and
 * holds `n` normalised taps starting at `start`. */
typedef struct {
    int start;
    int n;
    const float *w;
} AxisTaps;

static double lanczos3(double x) {
    if (x < 0.0) x = -x;
    if (x < 1e-9) return 1.0;
    if (x >= LANCZOS_RADIUS) return 0.0;
    double px = LANCZOS_PI * x;
    double px3 = px / LANCZOS_RADIUS;
    return (sin(px) / px) * (sin(px3) / px3);
}

/* Build the (identical) horizontal and vertical tap tables for a square
 * resize.  `weights` must hold `dst * max_taps` floats; `max_taps` is
 * returned so the caller can allocate before calling. */
static int axis_max_taps(int src, int dst) {
    double ratio = (double)src / (double)dst;
    double support = LANCZOS_RADIUS * (ratio > 1.0 ? ratio : 1.0);
    return (int)ceil(2.0 * support) + 2;
}

static void build_axis_taps(AxisTaps *taps, float *weights, int src, int dst,
                            int max_taps) {
    double ratio = (double)src / (double)dst;
    double fscale = ratio > 1.0 ? ratio : 1.0;
    double support = LANCZOS_RADIUS * fscale;

    for (int i = 0; i < dst; i++) {
        double center = (i + 0.5) * ratio - 0.5;
        int lo = (int)ceil(center - support);
        int hi = (int)floor(center + support);
        if (lo < 0) lo = 0;
        if (hi >= src) hi = src - 1;
        if (hi < lo) { /* cannot happen for dst > 0, but keep the loop sane */
            lo = hi = 0;
        }

        float *w = weights + (size_t)i * max_taps;
        double sum = 0.0;
        for (int s = lo; s <= hi; s++) {
            double v = lanczos3(((double)s - center) / fscale);
            w[s - lo] = (float)v;
            sum += v;
        }
        if (sum != 0.0) {
            float inv = (float)(1.0 / sum);
            for (int s = 0; s < hi - lo + 1; s++) w[s] *= inv;
        }
        taps[i].start = lo;
        taps[i].n = hi - lo + 1;
        taps[i].w = w;
    }
}

static uint8_t to_u8(float v) {
    int i = (int)lrintf(v);
    if (i < 0) return 0;
    if (i > 255) return 255;
    return (uint8_t)i;
}

/* Separable Lanczos-3 resize of a square RGB image into ARGB8888. */
static int resample_square(const uint8_t *src, int side, int dst,
                           uint8_t *argb) {
    if (side == dst) {
        for (int y = 0; y < dst; y++) {
            const uint8_t *s = src + (size_t)y * side * 3;
            uint8_t *d = argb + (size_t)y * dst * 4;
            for (int x = 0; x < dst; x++) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = 255;
                s += 3;
                d += 4;
            }
        }
        return 0;
    }

    int max_taps = axis_max_taps(side, dst);
    AxisTaps *taps = calloc((size_t)dst, sizeof(*taps));
    float *weights = malloc((size_t)dst * (size_t)max_taps * sizeof(float));
    float *tmp = malloc((size_t)dst * (size_t)side * 3 * sizeof(float));
    if (!taps || !weights || !tmp) {
        free(taps);
        free(weights);
        free(tmp);
        return -1;
    }
    build_axis_taps(taps, weights, side, dst, max_taps);

    /* Horizontal pass: dst x side RGB, kept in float so the vertical pass
     * sees the full filter output instead of an 8-bit clipped intermediate. */
    for (int y = 0; y < side; y++) {
        const uint8_t *row = src + (size_t)y * side * 3;
        float *out = tmp + (size_t)y * dst * 3;
        for (int x = 0; x < dst; x++) {
            const AxisTaps *t = &taps[x];
            float r = 0.0f, g = 0.0f, b = 0.0f;
            for (int k = 0; k < t->n; k++) {
                const uint8_t *p = row + (size_t)(t->start + k) * 3;
                float w = t->w[k];
                r += w * p[0];
                g += w * p[1];
                b += w * p[2];
            }
            out[x * 3 + 0] = r;
            out[x * 3 + 1] = g;
            out[x * 3 + 2] = b;
        }
    }

    /* Vertical pass: dst x dst ARGB8888. */
    for (int y = 0; y < dst; y++) {
        const AxisTaps *t = &taps[y];
        uint8_t *d = argb + (size_t)y * dst * 4;
        for (int x = 0; x < dst; x++) {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            for (int k = 0; k < t->n; k++) {
                const float *p = tmp + ((size_t)(t->start + k) * dst + x) * 3;
                float w = t->w[k];
                r += w * p[0];
                g += w * p[1];
                b += w * p[2];
            }
            d[x * 4 + 0] = to_u8(b);
            d[x * 4 + 1] = to_u8(g);
            d[x * 4 + 2] = to_u8(r);
            d[x * 4 + 3] = 255;
        }
    }

    free(tmp);
    free(weights);
    free(taps);
    return 0;
}

/* Centre-crop an RGB buffer to a square and resample it to max_side.  Does
 * not free rgb: the caller owns the decode buffer. */
static int finish_rgb(const uint8_t *rgb, int w, int h, int max_side,
                      CoverImage *out) {
    if (!rgb || w <= 0 || h <= 0 || max_side <= 0) return -1;
    int side = w < h ? w : h;
    int ox = (w - side) / 2;
    int oy = (h - side) / 2;
    uint8_t *argb = (uint8_t *)calloc((size_t)max_side * max_side, 4);
    if (!argb) return -1;

    if (side == max_side) {
        /* Decode/crop already at the tile size; centre-crop only. */
        for (int y = 0; y < max_side; y++) {
            const uint8_t *s = rgb + ((size_t)(oy + y) * w + ox) * 3;
            uint8_t *d = argb + (size_t)y * max_side * 4;
            for (int x = 0; x < max_side; x++) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = 255;
                s += 3;
                d += 4;
            }
        }
    } else {
        uint8_t *crop = (uint8_t *)malloc((size_t)side * side * 3);
        if (!crop) {
            free(argb);
            return -1;
        }
        for (int y = 0; y < side; y++)
            memcpy(crop + (size_t)y * side * 3,
                   rgb + ((size_t)(oy + y) * w + ox) * 3,
                   (size_t)side * 3);
        if (resample_square(crop, side, max_side, argb) != 0) {
            free(crop);
            free(argb);
            return -1;
        }
        free(crop);
    }

    out->data = argb;
    out->width = max_side;
    out->height = max_side;
    out->stride = max_side * 4;
    return 0;
}

static int load_jpeg(const char *path, int max_side, CoverImage *out) {
    if (!path || !out || max_side <= 0) return -1;
    memset(out, 0, sizeof(*out));

    FILE *f = fopen(path, "rbe");
    if (!f) return -1;

    struct jpeg_decompress_struct cinfo;
    struct jerr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jerr_exit;

    unsigned char *rgb = NULL;
    if (setjmp(jerr.jb)) {
        jpeg_destroy_decompress(&cinfo);
        free(rgb);
        fclose(f);
        return -1;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, f);
    jpeg_read_header(&cinfo, TRUE);

    /* Decode at 2-4x the tile size: enough source detail for Lanczos to
     * work with, but still far cheaper than a full 3000 px decode.  libjpeg
     * only offers 1/2, 1/4 and 1/8, so pick the largest step that stays at
     * or above 2*max_side. */
    int min_side = cinfo.image_width < cinfo.image_height
                       ? cinfo.image_width : cinfo.image_height;
    int denom = 1;
    while (denom < 8 && min_side / (denom * 2) >= 2 * max_side)
        denom *= 2;
    cinfo.scale_num = 1;
    cinfo.scale_denom = denom;

    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    int w = (int)cinfo.output_width;
    int h = (int)cinfo.output_height;
    if (w <= 0 || h <= 0) {
        jpeg_finish_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        fclose(f);
        return -1;
    }

    rgb = (unsigned char *)malloc((size_t)w * h * 3);
    if (!rgb) {
        jpeg_finish_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        fclose(f);
        return -1;
    }
    int stride = w * 3;
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgb + (size_t)cinfo.output_scanline * stride;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    fclose(f);

    int rc = finish_rgb(rgb, w, h, max_side, out);
    free(rgb);
    return rc;
}

/* Decode one still image through FFmpeg and hand back packed RGB. */
/* PNG: container decode + unfilter live in core/png_decode.c (zlib only), so
 * the same code runs on the device, the desktop host and the wasm build. */
static int load_png(const char *path, int max_side, CoverImage *out) {
    PngRgb img;
    if (png_decode_file(path, &img) != 0) return -1;
    int rc = finish_rgb(img.rgb, img.width, img.height, max_side, out);
    png_rgb_free(&img);
    return rc;
}

static int image_kind(const char *path) {
    FILE *f = fopen(path, "rbe");
    if (!f) return 0;
    unsigned char b[8];
    size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    if (n >= 2 && b[0] == 0xff && b[1] == 0xd8) return 1; /* JPEG */
    if (n >= 8 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) return 2;
    return 0;
}

int cover_load_rgba(const char *path, int max_side, CoverImage *out) {
    if (!path || !out || max_side <= 0) return -1;
    memset(out, 0, sizeof(*out));
    switch (image_kind(path)) {
    case 1: return load_jpeg(path, max_side, out);
    case 2: return load_png(path, max_side, out);
    default: return -1;
    }
}

int cover_load_rgba_thumb(const char *path, int max_side, CoverImage *out) {
    return cover_load_rgba(path, max_side, out);
}

void cover_image_free(CoverImage *img) {
    if (!img) return;
    free(img->data);
    memset(img, 0, sizeof(*img));
}
