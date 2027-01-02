/* signal_path.h - what happens to the sound between the file and the
 * headphones, step by step.
 *
 * The page shows only what the music service reports; a step says nothing when
 * the service does not know.  It stays open below the page a step opens. */
#ifndef PLAYER_PAGE_SIGNAL_PATH_H
#define PLAYER_PAGE_SIGNAL_PATH_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_path_step.h"

typedef enum {
    PATH_FILE = 0, PATH_EQ, PATH_EFFECTS, PATH_LEVEL, PATH_VOLUME, PATH_OUTPUT,
    PATH_STEPS
} PathStepId;

typedef struct {
    struct {
        UiStepState state;
        char sub[160];
        char value[32];
    } step[PATH_STEPS];
    char changed_by[160];   /* "" when nothing changes the sound */
} SignalPathModel;

typedef struct {
    void (*read)(void *ctx, SignalPathModel *out);
    void (*on_step)(void *ctx, PathStepId step);
    void (*on_close)(void *ctx);
    void *ctx;
} SignalPathHooks;

typedef struct SignalPath SignalPath;

/* `parent` is the content layer.  Created hidden. */
SignalPath *signal_path_create(lv_obj_t *parent, const UiFonts *fonts,
                               const SignalPathHooks *hooks);
/* Reads the model now and twice a second while it is open. */
void signal_path_open(SignalPath *p);
int  signal_path_is_open(const SignalPath *p);

#endif /* PLAYER_PAGE_SIGNAL_PATH_H */
