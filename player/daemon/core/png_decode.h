/* core/png_decode.h - minimal PNG -> RGB decoder for album art.
 *
 * Why not FFmpeg: the wasm dependency build compiles FFmpeg with
 * --disable-everything and no zlib, so its `png` decoder and `image2` demuxer
 * are simply absent from the web build (review P1-01).  Why not libpng: the
 * device rootfs does not ship it.  Why not LVGL's LodePNG: that is the LVGL
 * dependency core/ must not have.
 *
 * zlib is already linked by every target (`-lz`, `-sUSE_ZLIB=1`), so this
 * module only owns the PNG container: chunk walk, IDAT inflate, the five
 * filter types and bit-depth/colour-type expansion to 8-bit RGB.
 *
 * Supported: bit depths 1/2/4/8/16, colour types 0 (grey), 2 (RGB), 3
 * (palette), 4 (grey+alpha), 6 (RGBA), non-interlaced.  Interlaced (Adam7)
 * images are rejected; they are vanishingly rare as album art and would need
 * seven sub-image passes for no visible gain at 96-448 px.
 *
 * Alpha is dropped: cover art renders opaque over the shell's background.
 */
#ifndef PLAYER_CORE_PNG_DECODE_H
#define PLAYER_CORE_PNG_DECODE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *rgb;   /* width * height * 3 bytes, malloc'ed */
    int width;
    int height;
} PngRgb;

/* Decode a PNG buffer.  Returns 0 on success (out->rgb set, caller frees with
 * png_rgb_free), -1 on unsupported/corrupt input (out zeroed). */
int png_decode_rgb(const uint8_t *data, size_t len, PngRgb *out);

/* Same, reading the file into memory first. */
int png_decode_file(const char *path, PngRgb *out);

void png_rgb_free(PngRgb *img);

#endif /* PLAYER_CORE_PNG_DECODE_H */
