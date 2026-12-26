/* core/artwork.h - cover-art decode/crop/resample service (ADR-0098 Phase 1).
 *
 * Turns any album-art source into one square pixel buffer a frontend can hand
 * to its renderer: JPEG through libjpeg (DCT-scaled, so a 3000 px cover is
 * never decoded at full size on the A7) or PNG through FFmpeg's image
 * decoder, then centre-crop to a square and a separable Lanczos-3 resize.
 *
 * The result is the same 32-bit layout LVGL calls ARGB8888 (little-endian
 * 0xAARRGGBB, i.e. bytes B,G,R,A).  That is a pixel convention, not an LVGL
 * dependency: core/ must stay free of LVGL/EGL (ADR-0098 D2).
 *
 * Allocation: `CoverImage.data` comes from malloc(); release it with
 * cover_image_free().  The player's renderer takes ownership of the buffer.
 */
#ifndef PLAYER_CORE_ARTWORK_H
#define PLAYER_CORE_ARTWORK_H

#include <stdint.h>

typedef struct {
    uint8_t *data;   /* width * height * 4 bytes, B,G,R,A order */
    int width;
    int height;
    int stride;      /* width * 4 */
} CoverImage;

/* Decode `path` (JPEG or PNG, sniffed by signature), centre-crop it to a
 * square and resample to `max_side`.  Returns 0 on success, -1 on any failure
 * (unsupported or corrupt artwork, out of memory).  `out` is zeroed first. */
int cover_load_rgba(const char *path, int max_side, CoverImage *out);

/* The list-thumbnail worker's entry point; same pipeline, kept separate so the
 * two consumers can diverge (different caching, different sizes). */
int cover_load_rgba_thumb(const char *path, int max_side, CoverImage *out);

void cover_image_free(CoverImage *img);

#endif /* PLAYER_CORE_ARTWORK_H */
