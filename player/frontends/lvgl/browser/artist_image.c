/* artist_image.c - finds the picture file for an artist row (see internal.h). */
#include "frontends/lvgl/browser/internal.h"

/* Stored in BrowserItem.path once a lookup found nothing. */
#define NO_IMAGE "-"
/* Bounds the disk probes for an artist with many albums and no picture. */
#define MAX_ALBUM_DIRS 8

static int find_in(const char *dir, const char *base, char *out, size_t cap) {
    static const char *const ext[] = { "jpg", "jpeg", "png" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
        int n = snprintf(out, cap, "%s/%s.%s", dir, base, ext[i]);
        if (n > 0 && (size_t)n < cap && access(out, R_OK) == 0) return 1;
    }
    out[0] = 0;
    return 0;
}

static void safe_name(const char *name, char *out, size_t cap) {
    snprintf(out, cap, "%s", name);
    for (char *p = out; *p; p++)
        if ((unsigned char)*p < 32 || strchr("/\\:*?\"<>|", *p)) *p = '_';
}

/* Look in an album folder and up to two levels above it.  Edits `dir`. */
static int look_near(char *dir, const char *artist, BrowserLook look, void *out) {
    for (int up = 0; up < 3; up++) {
        /* A file in the music root belongs to nobody in particular. */
        if (!strcasecmp(dir, music_root()) || !strcasecmp(dir, music_sd_root()))
            break;
        if (look(dir, artist, out)) return 1;
        char *slash = strrchr(dir, '/');
        if (!slash || slash == dir) break;
        *slash = 0;
    }
    return 0;
}

int browser_artist_dirs(const char *artist, BrowserLook look, void *out) {
    if (!artist[0] || !strcmp(artist, UI_LIB_UNKNOWN_ARTIST)) return 0;
    /* Albums of one artist can live in different places (internal and SD). */
    char last[512] = "", dir[512];
    int total = ui_lib_count(), dirs = 0;
    for (int i = 0; i < total && dirs < MAX_ALBUM_DIRS; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t || t->ignored || strcmp(album_artist_name(t), artist)) continue;
        snprintf(dir, sizeof(dir), "%s", t->path);
        char *slash = strrchr(dir, '/');
        if (!slash) continue;
        *slash = 0;
        if (!strcmp(dir, last)) continue;
        snprintf(last, sizeof(last), "%s", dir);
        dirs++;
        if (look_near(dir, artist, look, out)) return 1;
    }
    return 0;
}

static int look_image(const char *dir, const char *artist, void *path) {
    char safe[128];
    BrowserItem *it = path;
    if (find_in(dir, "artist", it->path, sizeof(it->path))) return 1;
    safe_name(artist, safe, sizeof(safe));
    const char *folder = ui_base_name(dir);
    return (!strcasecmp(folder, artist) || !strcasecmp(folder, safe)) &&
           find_in(dir, "folder", it->path, sizeof(it->path));
}

static int find_image(BrowserItem *it) {
    char name[128], dir[512];
    if (!it->arg[0] || !strcmp(it->arg, UI_LIB_UNKNOWN_ARTIST)) return 0;
    safe_name(it->arg, name, sizeof(name));
    const char *roots[2] = { music_root(), music_sd_root() };
    for (int i = 0; i < 2; i++) {
        snprintf(dir, sizeof(dir), "%s/.artist-images", roots[i]);
        if (find_in(dir, name, it->path, sizeof(it->path))) return 1;
    }
    return browser_artist_dirs(it->arg, look_image, it);
}

const char *browser_artist_image(BrowserItem *it) {
    if (!it || it->type != IT_ARTIST) return "";
    if (!it->path[0] && !find_image(it))
        snprintf(it->path, sizeof(it->path), "%s", NO_IMAGE);
    return strcmp(it->path, NO_IMAGE) ? it->path : "";
}
