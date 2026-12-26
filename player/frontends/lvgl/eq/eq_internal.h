/* eq_internal.h - private surface of the EQ page.
 *
 *   eq/eq_ui.c      shell, header/view switch, apply simulation, lifecycle
 *   eq/eq_curve.c   software response canvas + node drag
 *   eq/eq_simple.c  通用 view (curve, three macro knobs, presets)
 *   eq/eq_pro.c     专业 view (scrollable bands + Preamp row, dialogs)
 *   wire/eq_math.c biquad/Q37/preset math shared with the camera-ready UI
 *                   (ADR-0100 D1: the pure math lives in the wire layer)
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
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdint.h>

#define EQ_UI_W UI_SCREEN_W
#define EQ_UI_H UI_CONTENT_H
/* Extra body height on the 854 panel; 0 on ZX300A, so every derived y below
 * is byte-identical to the old 480x800 layout. */
#define EQ_UI_EXTRA (UI_BODY_H - 668)

/* Canvas geometry in design units: left/right/top/bottom gutters for the
 * dB and frequency labels.  Kept in one place because the node drag mapping
 * and the drawing code must agree exactly. */
#define EQ_GRID_L 32
#define EQ_GRID_R 6
#define EQ_GRID_T 8
#define EQ_GRID_B 18

#define EQ_NODE_HIT 22   /* design-unit radius for grabbing a curve node */

typedef struct {
    lv_obj_t *obj;
    lv_draw_buf_t *buf;
    uint8_t *data;
    int stride;   /* bytes per row */
    int w, h;     /* design size */
    int pw, ph;   /* physical (scaled) size */
} EqCanvas;

typedef struct {
    int index;
    int x, y;     /* design coords, for hit testing */
} EqNodeHit;

typedef struct {
    EqCanvas canvas;
    EqUI *ui;
    int pro;      /* draw per-section lines and draggable nodes */
    int drag;     /* node being dragged, -1 when idle */
    int node_count;
    EqNodeHit node[EQ_BANDS];
    /* Axis numbers are real labels above the canvas, so they stay crisp and
     * use the built-in 14 px face (the text layer in the canvas would need
     * the same font anyway).  5 dB labels + 5 frequency labels. */
    lv_obj_t *axis[10];
} EqCurve;

typedef struct {
    lv_obj_t *box;        /* click/drag target, includes the name */
    lv_obj_t *arc;
    lv_obj_t *line;       /* needle */
    lv_obj_t *ticks[11];
    lv_obj_t *value;
    lv_obj_t *name;
    /* lv_line keeps the point array pointer, so the geometry must outlive
     * the call that sets it. */
    lv_point_precise_t needle_pts[2];
    lv_point_precise_t tick_pts[11][2];
    int knob;             /* 0 bass, 1 mid, 2 treble */
    int dragging;
    int moved;
    int start_y;
    double db;
    double start_value;
    uint32_t last_tap_ms;
} EqKnob;

typedef struct {
    lv_obj_t *root;
    EqCurve *curve;
    EqKnob knob[3];
    lv_obj_t *chip[EQ_PRESET_COUNT + 1];  /* four presets + 自定义 */
    lv_obj_t *apply_state;
    lv_obj_t *apply_btn;
} EqSimpleView;

typedef struct {
    lv_obj_t *card;
    lv_obj_t *head;
    lv_obj_t *dot;
    lv_obj_t *type;
    lv_obj_t *chev;
} EqBandRow;

/* One shared modal for all five slots.  Opening a row fills it from
 * ui->open_band instead of rebuilding an inline accordion body. */
typedef struct {
    lv_obj_t *shade;
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *close_btn;
    lv_obj_t *type_btn;
    lv_obj_t *fc_slider;
    lv_obj_t *fc_val;
    lv_obj_t *q_slider;
    lv_obj_t *q_val;
    lv_obj_t *g_slider;
    lv_obj_t *g_val;
    lv_obj_t *sw;
    lv_obj_t *done_btn;
} EqBandDialog;

typedef struct {
    lv_obj_t *shade;
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *close_btn;
    lv_obj_t *sw;
    lv_obj_t *slider;
    lv_obj_t *value;
    lv_obj_t *done_btn;
} EqPreampDialog;

/* Sixth row in the same scrollable slot list; visually identical to a band
 * row but with a "P" marker and the current auto/manual read-out. */
typedef struct {
    lv_obj_t *card;
    lv_obj_t *head;
    lv_obj_t *dot;
    lv_obj_t *label;
    lv_obj_t *state;
    lv_obj_t *chev;
} EqPreampRow;

typedef enum {
    EQ_NUM_FC = 0,
    EQ_NUM_Q,
    EQ_NUM_GAIN,
    EQ_NUM_PREAMP
} EqNumField;

typedef struct EqProfiles EqProfiles;

typedef struct {
    EqUI *ui;
    lv_obj_t *root;
    EqCurve *curve;
    lv_obj_t *list;
    EqBandRow row[EQ_BANDS];
    EqBandDialog dlg;
    EqPreampDialog pdlg;
    EqPreampRow preamp;
    lv_obj_t *apply_state;
    lv_obj_t *peak_label;
    lv_obj_t *seg_count;
    lv_obj_t *apply_btn;
    lv_obj_t *reset_btn;
} EqProView;

struct EqUI {
    const UiFonts *fonts;
    EqHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *header;
    lv_obj_t *title;
    lv_obj_t *profile_btn;
    lv_obj_t *profile_label;
    lv_obj_t *seg;
    lv_obj_t *seg_btn[2];
    lv_obj_t *body;

    EqSimpleView *simple;
    EqProView *pro;
    EqProfiles *profiles;
    UiNumPad *numpad;
    UiTextPad *textpad;

    char profile_dir[512];
    char active_id[sizeof(((EqProfileInfo *)0)->id)];
    char active_name[EQ_PROFILE_NAME_MAX + 1];
    int edit_field;     /* EqNumField while the keypad is open */
    int edit_band;

    EqState st;
    EqView view;
    int open_band;      /* -1: all collapsed */
    int selected;       /* highlighted curve node */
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
const char *eq_apply_label(const EqUI *ui);
void eq_ui_mark_dirty(EqUI *ui);
void eq_ui_set_view(EqUI *ui, EqView view);
void eq_ui_apply(EqUI *ui);
void eq_ui_curve_press(EqUI *ui, int index);
void eq_ui_curve_drag(EqUI *ui, int index, double fc, double gain);
void eq_ui_curve_release(EqUI *ui);
void eq_profile_header_update(EqUI *ui);

/* ---- eq_edit.c ---------------------------------------------------- */
void eq_edit_open_num(EqUI *ui, EqNumField field, int band);
void eq_edit_close(EqUI *ui);
int  eq_edit_is_open(const EqUI *ui);

/* ---- eq_profiles.c ------------------------------------------------- */
EqProfiles *eq_profiles_create(EqUI *ui, lv_obj_t *parent);
void eq_profiles_destroy(EqUI *ui);
void eq_profiles_open(EqUI *ui);
void eq_profiles_close(EqUI *ui);
int  eq_profiles_is_open(const EqUI *ui);
int  eq_profiles_confirm_open(const EqUI *ui);
void eq_profiles_close_confirm(EqUI *ui);
void eq_profiles_refresh(EqUI *ui);
void eq_profiles_demo(EqUI *ui, int empty);
void eq_profiles_open_save_as(EqUI *ui);
void eq_profiles_open_delete_demo(EqUI *ui);

/* Shared widget constructors.  `pill` is the rounded chip/segment button used
 * by the view switch and presets. */
lv_obj_t *eq_pill(lv_obj_t *parent, int x, int y, int w, int h,
                  const char *text, const lv_font_t *font,
                  lv_event_cb_t cb, void *user);
void eq_pill_style(lv_obj_t *pill, int mode);
lv_obj_t *eq_switch(lv_obj_t *parent, int x, int y, int checked,
                    lv_event_cb_t cb, void *user);
lv_obj_t *eq_slider(lv_obj_t *parent, int x, int y, int w, int min, int max,
                    int value);
void eq_slider_set_disabled(lv_obj_t *slider, int disabled);
void eq_button_set(lv_obj_t *btn, const char *text, int disabled, int accent);
lv_obj_t *eq_card(lv_obj_t *parent, int x, int y, int w, int h, int radius,
                  lv_color_t bg, lv_color_t border);

/* ---- eq_curve.c ---------------------------------------------------- */
EqCurve *eq_curve_create(EqUI *ui, lv_obj_t *parent, int x, int y,
                         int w, int h);
void eq_curve_destroy(EqCurve *curve);
void eq_curve_draw(EqCurve *curve, const EqChain *chain);
lv_obj_t *eq_curve_obj(const EqCurve *curve);

/* ---- eq_simple.c --------------------------------------------------- */
EqSimpleView *eq_simple_create(EqUI *ui, lv_obj_t *parent);
void eq_simple_destroy(EqSimpleView *view);
void eq_simple_update(EqUI *ui);
void eq_simple_show(EqSimpleView *view, int on);

/* ---- eq_pro.c ------------------------------------------------------ */
EqProView *eq_pro_create(EqUI *ui, lv_obj_t *parent);
void eq_pro_destroy(EqProView *view);
void eq_pro_update(EqUI *ui);
void eq_pro_rebuild_rows(EqUI *ui);
void eq_pro_show(EqProView *view, int on);
void eq_pro_open_dialog(EqUI *ui, int index);
void eq_pro_close_dialog(EqUI *ui);
int  eq_pro_dialog_open(const EqUI *ui);
void eq_pro_open_preamp_dialog(EqUI *ui);
void eq_pro_close_preamp_dialog(EqUI *ui);
int  eq_pro_preamp_dialog_open(const EqUI *ui);

#endif /* PLAYER_EQ_INTERNAL_H */
