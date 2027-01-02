/* eq_internal.h - private surface of the EQ pages.
 *
 *   eq/eq_ui.c        shell, which page is open, apply, lifecycle
 *   eq/eq_sound.c     Sound: curve, bass/mid/treble, presets, effects
 *   eq/eq_pro.c       Equalizer: graph with five points, one band at a time
 *   eq/eq_profiles.c  Headphones: the named profiles
 *   eq/eq_curve.c     the response line of the first two
 *   eq/eq_edit.c      exact entry on the number pad
 *   eq/eq_debug.c     states for the test pictures
 *   wire/eq_math.c    biquad/Q37/preset math (ADR-0100 D1)
 *
 * Nothing outside player/eq/ includes this file (ADR-0027 layering).
 */
#ifndef PLAYER_EQ_INTERNAL_H
#define PLAYER_EQ_INTERNAL_H

#include "frontends/lvgl/eq/eq.h"
#include "shared/eq_types.h"
#include "shared/wire/eq_math.h"
#include "shared/eq_profile.h"
#include "frontends/lvgl/ui/ui_input.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_tune.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define EQ_CURVE_W 432
#define EQ_CURVE_H 112
#define EQ_GRAPH_H 208
#define EQ_FOOT_H  (UI_TOUCH + UI_GAP + UI_MARGIN)
#define EQ_TAB_PRE EQ_BANDS     /* `selected`: the preamp instead of a band */

typedef struct {
    EqUI *ui;
    lv_obj_t *canvas;
    lv_draw_buf_t *buf;
    lv_obj_t *point[EQ_BANDS];      /* only with `graph` */
    int graph;
    int x, y, h;
    int bottom;                     /* y of -12 dB, where the fill ends */
    int px[EQ_BANDS], py[EQ_BANDS];
    int drag, moved;                /* the point under the finger, or -1 */
    int grab_x, grab_y, from_x, from_y;
} EqCurve;

typedef enum {
    EQ_NUM_FC = 0,
    EQ_NUM_Q,
    EQ_NUM_GAIN,
    EQ_NUM_PREAMP
} EqNumField;

typedef struct EqSound EqSound;
typedef struct EqPro EqPro;
typedef struct EqProfiles EqProfiles;

struct EqUI {
    const UiFonts *fonts;
    EqHooks hooks;

    lv_obj_t *overlay;
    UiHeader header;
    lv_obj_t *profile_btn;
    lv_obj_t *body;
    lv_obj_t *foot;         /* only there while something waits for Apply */
    lv_obj_t *foot_text;
    lv_obj_t *apply_btn;

    EqSound *sound;
    EqPro *pro;
    EqProfiles *profiles;
    UiNumPad *numpad;
    UiTextPad *textpad;

    char profile_dir[512];
    char active_id[sizeof(((EqProfileInfo *)0)->id)];
    char active_name[EQ_PROFILE_NAME_MAX + 1];
    int edit_field;     /* EqNumField while the keypad is open */
    int edit_band;

    EqState st;
    EqView view;        /* EQ_VIEW_SIMPLE: Sound, EQ_VIEW_PRO: Equalizer */
    int from_sound;     /* the back arrow of Equalizer leads to Sound */
    int selected;       /* band 0..4 or EQ_TAB_PRE */
    int visible;
    int applying;
    /* 1: the in-flight apply was triggered by a clock-family switch rather than
     * by the user, so it must not toast (P1-01). */
    int apply_quiet;
    char error[160];
    lv_timer_t *apply_poll;
    EqBackend *backend;
    int backend_started;
    int demo;
    /* Bumped on every edit; the backend result only clears dirty when the
     * state it started with is still current. */
    unsigned revision;
    unsigned apply_revision;
    double pending_comp_db;
    double applied_comp_db;

    /* Guards VALUE_CHANGED/switch callbacks while refresh() writes widgets. */
    int updating;
};

/* ---- eq_ui.c ------------------------------------------------------- */
void eq_ui_refresh(EqUI *ui);
void eq_ui_mark_dirty(EqUI *ui);
void eq_ui_set_view(EqUI *ui, EqView view);
void eq_ui_apply(EqUI *ui);
void eq_ui_select(EqUI *ui, int tab);
void eq_ui_curve_drag(EqUI *ui, int band, double fc, double gain);
/* A page below the header that scrolls and makes room for the Apply line. */
lv_obj_t *eq_ui_page(EqUI *ui);

/* ---- eq_edit.c ---------------------------------------------------- */
/* "+3.0" or, with a real minus sign, "-3.0". */
void eq_db_text(double db, char *buf, size_t n);
void eq_edit_open_num(EqUI *ui, EqNumField field, int band);
void eq_edit_close(EqUI *ui);
int  eq_edit_is_open(const EqUI *ui);

/* ---- eq_profiles.c ------------------------------------------------- */
EqProfiles *eq_profiles_create(EqUI *ui, lv_obj_t *parent);
void eq_profiles_destroy(EqUI *ui);
void eq_profiles_open(EqUI *ui);
void eq_profiles_close(EqUI *ui);
int  eq_profiles_is_open(const EqUI *ui);
void eq_profiles_refresh(EqUI *ui);
void eq_profiles_demo(EqUI *ui, int empty);
void eq_profiles_open_save_as(EqUI *ui);
void eq_profiles_open_delete_demo(EqUI *ui);

/* ---- eq_curve.c ---------------------------------------------------- */
/* `graph`: EQ_GRAPH_H high, with five points to drag.  Else EQ_CURVE_H. */
EqCurve *eq_curve_create(EqUI *ui, lv_obj_t *parent, int x, int y, int graph);
void eq_curve_destroy(EqCurve *curve);
void eq_curve_draw(EqCurve *curve, const EqState *st, const EqChain *chain,
                   int selected);

/* ---- eq_sound.c ---------------------------------------------------- */
EqSound *eq_sound_create(EqUI *ui);
void eq_sound_destroy(EqSound *view);
void eq_sound_update(EqUI *ui);
void eq_sound_effects(EqUI *ui);
lv_obj_t *eq_sound_page(EqSound *view);

/* ---- eq_pro.c ------------------------------------------------------ */
EqPro *eq_pro_create(EqUI *ui);
void eq_pro_destroy(EqPro *view);
void eq_pro_update(EqUI *ui);
lv_obj_t *eq_pro_page(EqPro *view);
/* The list of shapes; closing returns 0 when it was not open. */
void eq_pro_open_choice(EqUI *ui);
int  eq_pro_close_choice(EqUI *ui);

#endif /* PLAYER_EQ_INTERNAL_H */
