/* browser_files.c - the directory browser: one page per directory.
 *
 * See browser_internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/app/app_runtime.h"

int dir_entry_cmp(const void *a, const void *b) {
    const DirEntry *x = a, *y = b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    int r = strcasecmp(x->name, y->name);
    if (r) return r;
    /* Deterministic order when two names differ only in case; the queue keeps
     * this same filename order (ADR-0039). */
    return strcmp(x->name, y->name);
}

void build_files_root(BrowserUI *b) {
    set_section(b, TR(STR_BR_STORAGE));
    const char *roots[2] = {music_root(), music_sd_root()};
    const char *names[2] = {TR(STR_INTERNAL_STORAGE), TR(STR_SD_CARD)};
    const char *icons[2] = {LV_SYMBOL_DRIVE, LV_SYMBOL_SD_CARD};

    for (int i = 0; i < 2; i++) {
        int ok = access(roots[i], R_OK) == 0;
        item_add(b, IT_DIR, 0, roots[i], NULL, icons[i], names[i],
                 roots[i], ok ? TR(STR_BR_MOUNTED) : TR(STR_BR_UNMOUNTED), 1);
    }
}

void build_files_dir(BrowserUI *b) {
    DirEntry *ents = calloc(B_MAX_DIR, sizeof(*ents));
    int n = 0;
    DIR *d = opendir(b->page.arg);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && n < B_MAX_DIR) {
            if (de->d_name[0] == '.') continue;
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", b->page.arg, de->d_name);
            struct stat st;
            if (stat(path, &st) != 0) continue;
            int isdir = S_ISDIR(st.st_mode);
            if (!isdir && !ui_is_audio(de->d_name)) continue;
            snprintf(ents[n].name, sizeof(ents[n].name), "%s", de->d_name);
            ents[n].is_dir = isdir;
            ents[n].size = st.st_size;
            n++;
        }
        closedir(d);
    }
    qsort(ents, (size_t)n, sizeof(*ents), dir_entry_cmp);

    char sub[64];
    snprintf(sub, sizeof(sub), TR(STR_BR_COUNT_ITEMS), n);
    set_section(b, sub);
    if (n == 0) {
        set_empty(b, TR(STR_BR_EMPTY_DIR));
        free(ents);
        return;
    }

    int page_ignored = ui_dirconfig_effective(b->page.arg);
    for (int i = 0; i < n; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", b->page.arg, ents[i].name);
        char sizebuf[32] = "";
        int ignored = 0;
        if (ents[i].is_dir)
            ignored = page_ignored || ui_dirconfig_own_ignore(path);
        else
            ui_human_size(ents[i].size, sizebuf, sizeof(sizebuf));
        item_add(b, ents[i].is_dir ? IT_DIR : IT_PLAY_PATH, 0, path, NULL,
                 ents[i].is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO,
                 ents[i].name,
                 ents[i].is_dir
                     ? (ignored ? TR(STR_BR_FOLDER_IGNORED) : TR(STR_BR_FOLDER))
                     : TR(STR_BR_AUDIO_FILE),
                 ents[i].is_dir ? NULL : sizebuf, 0);
    }
    free(ents);
}
