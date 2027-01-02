/* app_path_wiring.c - Signal path: reads the steps from the committed view and
 * opens the page behind each of them. */
#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/page/signal_path.h"
#include "frontends/lvgl/ui/ui_effects.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_library.h"
#include "frontends/lvgl/ui/ui_module.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "shared/i18n.h"
#include "shared/pathcfg.h"

#include <stdio.h>
#include <string.h>

static SignalPath *g_path;

static void add_name(SignalPathModel *m, const char *name) {
    const size_t n = strlen(m->changed_by);
    if (n + strlen(name) + 3 > sizeof(m->changed_by)) return;
    snprintf(m->changed_by + n, sizeof(m->changed_by) - n, "%s%s", n ? ", " : "", name);
}

static void khz(char *buf, size_t n, int rate, int bits) {
    char r[16];
    if (rate <= 0) return;
    snprintf(r, sizeof(r), rate % 1000 ? "%.1f" : "%.0f", rate / 1000.0);
    if (bits > 0) snprintf(buf, n, "%s / %d", r, bits);
    else snprintf(buf, n, "%s kHz", r);
}

/* A wireless output by name; the tone table is in the wired path only. */
static int wireless(const MfView *v, char *sub, size_t n, int *rate) {
    if (v->airplay.connected) {
        snprintf(sub, n, "AirPlay%s%s", v->airplay.current_name[0] ? ", " : "",
                 v->airplay.current_name);
        *rate = v->airplay.sample_rate;
        return 1;
    }
    if (!v->bt.source_connected) return 0;
    const char *codec = v->bt.codec;
    snprintf(sub, n, "%s%s%s", TR(STR_SET_PAGE_BLUETOOTH), codec[0] ? ", " : "", codec);
    *rate = v->bt.sample_rate;
    return 1;
}

static void step_switch(SignalPathModel *m, PathStepId id, int on, const char *sub,
                        const char *name) {
    m->step[id].state = on ? UI_STEP_ON : UI_STEP_OFF;
    snprintf(m->step[id].sub, sizeof(m->step[id].sub), "%s", sub);
    snprintf(m->step[id].value, sizeof(m->step[id].value), "%s",
             TR(on ? STR_ON : STR_OFF));
    if (on) add_name(m, name);
}

static void read_eq(PlayerUI *ui, const MfView *v, SignalPathModel *m, int air) {
    const int on = !air && ui_eq_shapes(&v->eq);
    const char *name = on ? app_eq_profile_name(ui) : "";
    step_switch(m, PATH_EQ, on, name[0] ? name
                : TR(air ? STR_PATH_EQ_WIRED : on ? STR_PATH_EQ_ON : STR_PATH_EQ_FLAT),
                TR(STR_EQ_TITLE));
}

static void read_model(void *ctx, SignalPathModel *m) {
    PlayerUI *ui = (PlayerUI *)ctx;
    const MfView *v = ui_view(ui);
    if (!v) return;
    const MfTrackInfo *t = v->playback.song >= 0 ? ui_lib_borrow(v->playback.song) : NULL;
    if (t) {
        snprintf(m->step[PATH_FILE].sub, sizeof(m->step[PATH_FILE].sub),
                 TR(music_path_is_sd(t->path) ? STR_PATH_ON_SD_FMT : STR_PATH_ON_INTERNAL_FMT),
                 t->codec ? t->codec : "");
        khz(m->step[PATH_FILE].value, sizeof(m->step[PATH_FILE].value), t->sample_rate,
            t->bit_depth);
    }

    char out[160] = "", names[160];
    int rate = 0;
    const int air = wireless(v, out, sizeof(out), &rate);
    read_eq(ui, v, m, air);

    ui_effects_names(names, sizeof(names));
    const char *idle = ui_effects_idle_text();
    const int fx = names[0] && !idle;
    step_switch(m, PATH_EFFECTS, fx, idle ? idle : names[0] ? names : TR(STR_PATH_FX_NONE),
                names);
    const int level = volume_loudness_on_cb(ui);
    step_switch(m, PATH_LEVEL, level, TR(level ? STR_PATH_LEVEL_ON : STR_PATH_LEVEL_OFF),
                TR(STR_PATH_LEVEL));

    snprintf(m->step[PATH_VOLUME].sub, sizeof(m->step[PATH_VOLUME].sub), "%s",
             TR(STR_PATH_VOLUME_RANGE));
    snprintf(m->step[PATH_VOLUME].value, sizeof(m->step[PATH_VOLUME].value), "%d",
             (int)v->volume.value);

    if (!air) {
        snprintf(out, sizeof(out), "%s", TR(v->route.headphone ? STR_PATH_JACK
                                                               : STR_PATH_NO_JACK));
        rate = fx ? ui_effects_out_rate() : 0;
    } else {
        /* Sent in another form than the file has. */
        add_name(m, out);
        m->step[PATH_OUTPUT].state = UI_STEP_ON;
    }
    snprintf(m->step[PATH_OUTPUT].sub, sizeof(m->step[PATH_OUTPUT].sub), "%s", out);
    khz(m->step[PATH_OUTPUT].value, sizeof(m->step[PATH_OUTPUT].value), rate, 0);
}

static void step_cb(void *ctx, PathStepId step) {
    PlayerUI *ui = (PlayerUI *)ctx;
    const MfView *v = ui_view(ui);
    switch (step) {
    case PATH_FILE: player_ui_open_trackinfo(ui); break;
    case PATH_EQ: player_ui_open_eq_full(ui); break;
    case PATH_EFFECTS: player_ui_open_settings(ui, "dsp"); break;
    case PATH_LEVEL: player_ui_open_settings(ui, "sound"); break;
    case PATH_VOLUME: player_ui_volume_pop(ui, 1); break;
    default:
        player_ui_open_settings(ui, v && v->airplay.connected ? "airplay"
                                    : v && v->bt.source_connected ? "bluetooth-source"
                                                                  : "sound");
    }
}

static void closed_cb(void *ctx) { ui_page_leave((PlayerUI *)ctx); }

void player_ui_open_path(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    if (!g_path) {
        SignalPathHooks hooks = { .read = read_model, .on_step = step_cb,
                                  .on_close = closed_cb, .ctx = ui };
        g_path = signal_path_create(ui->content, &ui->fonts, &hooks);
    }
    if (!g_path || signal_path_is_open(g_path)) return;
    ui_effects_want();
    ui_page_enter(ui);
    signal_path_open(g_path);
}
