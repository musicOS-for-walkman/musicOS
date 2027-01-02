/* eq_edit.c - exact numeric entry for the PEQ parameters.
 *
 * Tapping a value on the Equalizer page opens the number pad with the field's
 * range and precision.  It only edits ui->st and marks it dirty, exactly like a slider move, so
 * the page's explicit "应用" remains the single hardware write path.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>

void eq_db_text(double db, char *buf, size_t n) {
    const double a = round(fabs(db) * 10.0) / 10.0;
    snprintf(buf, n, "%s%.1f", a < 0.05 ? "" : db > 0.0 ? "+" : "\xE2\x88\x92", a);
}

static void num_confirm(void *ctx, double value) {
    EqUI *ui = (EqUI *)ctx;
    if (!ui) return;
    int b = ui->edit_band;
    switch ((EqNumField)ui->edit_field) {
        case EQ_NUM_FC:
            if (b < 0 || b >= EQ_BANDS) return;
            ui->st.band[b].fc = value;
            break;
        case EQ_NUM_Q:
            if (b < 0 || b >= EQ_BANDS) return;
            ui->st.band[b].q = value;
            break;
        case EQ_NUM_GAIN:
            if (b < 0 || b >= EQ_BANDS) return;
            ui->st.band[b].gain = value;
            break;
        case EQ_NUM_PREAMP:
            ui->st.preamp_manual = value;
            ui->st.preamp_auto = 0;
            break;
        default:
            return;
    }
    eq_ui_mark_dirty(ui);
}

void eq_edit_open_num(EqUI *ui, EqNumField field, int band) {
    if (!ui || !ui->numpad) return;
    char where[64];
    UiNumPadConfig cfg = {0};
    cfg.on_confirm = num_confirm;
    cfg.ctx = ui;

    switch (field) {
        case EQ_NUM_FC: {
            if (band < 0 || band >= EQ_BANDS) return;
            const EqBand *b = &ui->st.band[band];
            cfg.title = TR(STR_EQ_FIELD_FREQ);
            cfg.unit = "Hz";
            cfg.min = 20.0;
            cfg.max = 20000.0;
            cfg.decimals = 0;
            cfg.allow_sign = 0;
            cfg.value = b->fc;
            break;
        }
        case EQ_NUM_Q: {
            if (band < 0 || band >= EQ_BANDS) return;
            const EqBand *b = &ui->st.band[band];
            cfg.title = "Q";
            cfg.unit = "";
            cfg.min = 0.10;
            cfg.max = 10.00;
            cfg.decimals = 2;
            cfg.allow_sign = 0;
            cfg.value = b->q;
            break;
        }
        case EQ_NUM_GAIN: {
            if (band < 0 || band >= EQ_BANDS) return;
            const EqBand *b = &ui->st.band[band];
            cfg.title = TR(STR_EQ_FIELD_GAIN);
            cfg.unit = "dB";
            cfg.min = -12.0;
            cfg.max = 12.0;
            cfg.decimals = 1;
            cfg.allow_sign = 1;
            cfg.value = b->gain;
            break;
        }
        case EQ_NUM_PREAMP:
            cfg.title = TR(STR_EQ_PREAMP);
            cfg.unit = "dB";
            cfg.min = -24.0;
            cfg.max = 0.0;
            cfg.decimals = 1;
            cfg.allow_sign = 1;
            cfg.value = ui->st.preamp_manual;
            break;
        default:
            return;
    }

    if (field == EQ_NUM_PREAMP) snprintf(where, sizeof(where), "%s", TR(STR_EQ_TITLE));
    else snprintf(where, sizeof(where), TR(STR_EQ_NUM_WHERE_FMT), band + 1);
    cfg.sub = where;
    ui->edit_field = (int)field;
    ui->edit_band = band;
    ui_numpad_open(ui->numpad, &cfg);
}

void eq_edit_close(EqUI *ui) {
    if (ui && ui->numpad) ui_numpad_close(ui->numpad);
}

int eq_edit_is_open(const EqUI *ui) {
    return ui && ui->numpad && ui_numpad_is_open(ui->numpad);
}
