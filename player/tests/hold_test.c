/* hold_test.c - HOLD switch: touch lock and settling (app/indev_lvgl.c).
 * The real input code on a real LVGL pointer, fed with scripted events. */
#include "frontends/lvgl/app/indev_lvgl.h"
#include "musicos_platform/input.h"

#include <stdio.h>
#include <string.h>

static int g_fail;
#define CHECK(c) do { if (!(c)) { g_fail++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ---- platform stand-in ------------------------------------------------ */
static MpInputEvent g_q[16];
static int g_head, g_tail;
int  mp_input_init(int w, int h) { (void)w; (void)h; return 0; }
void mp_input_close(void) {}
int  mp_input_poll(MpInputEvent *out) {
    if (g_head == g_tail) return 0;
    *out = g_q[g_head++];
    if (g_head == g_tail) g_head = g_tail = 0;
    return 1;
}
void mp_input_set_key_grab(bool on) { (void)on; }
int  mp_input_fd(void) { return -1; }
int  mp_input_key_fd(void) { return -1; }
static int g_key_down;
bool mp_input_key_down(int code) { return code == g_key_down; }
void mp_input_idle(int ms) { (void)ms; }
bool mp_input_should_quit(void) { return false; }

/* ---- script ------------------------------------------------------------ */
static uint32_t g_now;
static uint32_t tick(void) { return g_now; }
static lv_indev_t *g_dev;
static int g_on, g_off, g_refused, g_keys, g_clicks;

static void on_hold(void *ctx, int on, int moved) {
    (void)ctx;
    if (!moved) g_refused++;
    else if (on) g_on++;
    else g_off++;
}
static void on_key(int code, void *ctx) { (void)code; (void)ctx; g_keys++; }
static int g_long, g_long_used;
static int on_long(int code, void *ctx) { (void)ctx; g_long += code == 115; return g_long_used; }
static void on_click(lv_event_t *e) { (void)e; g_clicks++; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    (void)a; (void)px;
    lv_display_flush_ready(d);
}

static void run(int ms) {
    for (; ms > 0; ms -= 10) {
        g_now += 10;
        lv_indev_read(g_dev);
    }
}
static void send(MpInputKind kind, int pressed) {
    MpInputEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.pressed = pressed != 0;
    ev.keycode = 115;
    ev.x = ev.y = 100;
    g_q[g_tail++] = ev;
    run(10);
}
static void repeat(void) {
    g_q[g_tail++] = (MpInputEvent){ .kind = MP_IN_KEY, .keycode = 115, .repeat = true };
    run(10);
}
static void hold(int on) { send(MP_IN_HOLD, on); }
static void down(void) { send(MP_IN_PRESS, 1); }
static void up(void) { send(MP_IN_RELEASE, 0); run(20); }
static void tap(void) { down(); run(30); up(); }
static void clear(void) { g_on = g_off = g_refused = g_keys = g_clicks = 0; }

int main(void) {
    static uint8_t buf[480 * 10 * 4];
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *disp = lv_display_create(480, 800);
    lv_display_set_flush_cb(disp, flush);
    lv_display_set_buffers(disp, buf, NULL, sizeof(buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_t *btn = lv_obj_create(lv_screen_active());
    lv_obj_set_size(btn, 480, 800);
    lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, NULL);
    lv_obj_update_layout(btn);
    CHECK(indev_lvgl_init(disp) == 0);
    g_dev = lv_indev_get_next(NULL);
    indev_lvgl_set_hold_cb(on_hold, NULL);
    indev_lvgl_set_key_cb(on_key, NULL);

    tap();
    CHECK(g_clicks == 1);

    /* On: one message, no touch, keys still work. */
    clear();
    hold(1);
    run(400);
    CHECK(g_on == 1 && g_off == 0);
    tap();
    CHECK(g_clicks == 0 && g_refused == 1);
    send(MP_IN_KEY, 1);
    CHECK(g_keys == 1);

    /* Knocked while on: no message, never unlocked. */
    clear();
    for (int i = 0; i < 6; i++) {
        hold(0);
        run(80);
        tap();
        hold(1);
        run(80);
    }
    run(600);
    CHECK(g_on == 0 && g_off == 0 && g_clicks == 0);

    /* Off: one message, touch works again. */
    clear();
    hold(0);
    run(400);
    CHECK(g_on == 0 && g_off == 1);
    tap();
    CHECK(g_clicks == 1 && g_refused == 0);

    /* Knocked while off: no message and touch still works afterwards. */
    clear();
    for (int i = 0; i < 6; i++) {
        hold(1);
        run(80);
        hold(0);
        run(80);
    }
    run(600);
    CHECK(g_on == 0 && g_off == 0);
    tap();
    CHECK(g_clicks == 1);

    /* A touch is refused at once, before the switch has settled. */
    clear();
    hold(1);
    tap();
    CHECK(g_clicks == 0);
    run(400);
    CHECK(g_on == 1);
    hold(0);
    run(400);

    /* A knock during a touch leaves the touch alone... */
    clear();
    down();
    hold(1);
    run(30);
    hold(0);
    up();
    CHECK(g_clicks == 1);
    /* ...but really switching on cancels it instead of clicking. */
    clear();
    run(400);
    down();
    hold(1);
    run(400);
    up();
    CHECK(g_clicks == 0 && g_on == 1);

    /* Volume key: a short press is one step and nothing else. */
    hold(0);
    run(400);
    indev_lvgl_set_long_key_cb(on_long, NULL);
    clear();
    g_key_down = 115;
    send(MP_IN_KEY, 1);
    run(INDEV_LONG_KEY_MS - 100);
    g_key_down = 0;
    run(1000);
    CHECK(g_keys == 1 && g_long == 0);
    /* Held: one step, reported once, and repeats stay quiet when it is used. */
    clear();
    g_long_used = 1;
    g_key_down = 115;
    send(MP_IN_KEY, 1);
    repeat();
    CHECK(g_keys == 1);
    run(INDEV_LONG_KEY_MS + 200);
    repeat();
    CHECK(g_keys == 1 && g_long == 1);
    g_key_down = 0;
    run(50);
    /* Not used (the page is open already): repeats go on as before. */
    clear();
    g_long = g_long_used = 0;
    g_key_down = 115;
    send(MP_IN_KEY, 1);
    run(INDEV_LONG_KEY_MS + 50);
    repeat();
    CHECK(g_keys == 2 && g_long == 1);
    g_key_down = 0;
    run(50);
    /* HOLD on: the key still works, the long press does not. */
    hold(1);
    run(400);
    clear();
    g_long = 0;
    g_key_down = 115;
    send(MP_IN_KEY, 1);
    run(INDEV_LONG_KEY_MS + 200);
    CHECK(g_keys == 1 && g_long == 0);

    indev_lvgl_close();
    if (g_fail) printf("hold_test: %d failure(s)\n", g_fail);
    else printf("hold_test: OK\n");
    return g_fail != 0;
}
