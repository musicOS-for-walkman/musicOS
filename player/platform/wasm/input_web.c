// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
/* input_web.c - browser DOM pointer/wheel/key input for WASM (zero LVGL). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "musicos_platform/input.h"
#include "../common/mp_input_queue.h"

#include <emscripten.h>
#include <stdint.h>
#include <string.h>

#define WEB_EV_MOVE 1
#define WEB_EV_DOWN 2
#define WEB_EV_UP   3
#define WEB_EV_KEY  4
#define WEB_EV_MAX  32

static bool         g_down;
static bool         g_quit;
static MpInputQueue g_queue;
static MpTouchTrace g_trace;
static int32_t      g_events[WEB_EV_MAX * 4];

EM_JS(void, web_indev_install, (int ui_w, int ui_h), {
  var canvas = Module.canvas || document.querySelector('#canvas');
  if (!canvas || canvas.__musicosIndev) return;
  canvas.__musicosIndev = true;
  canvas.style.touchAction = 'none';
  var q = Module.__musicosEvents = [];
  function push(type, clientX, clientY, code) {
    var r = canvas.getBoundingClientRect();
    if (r.width <= 0 || r.height <= 0) return;
    var x = Math.round((clientX - r.left) * ui_w / r.width);
    var y = Math.round((clientY - r.top) * ui_h / r.height);
    if (x < 0) x = 0; if (x > ui_w - 1) x = ui_w - 1;
    if (y < 0) y = 0; if (y > ui_h - 1) y = ui_h - 1;
    if (q.length > 256) q.shift();
    q.push([type, x, y, code || 0]);
  }
  var cur = { cx: 0, cy: 0 };
  function track(clientX, clientY) {
    cur.cx = clientX;
    cur.cy = clientY;
  }
  canvas.addEventListener('pointerdown', function (e) {
    canvas.setPointerCapture && canvas.setPointerCapture(e.pointerId);
    track(e.clientX, e.clientY);
    push(2, e.clientX, e.clientY, 0);
    e.preventDefault();
  });
  canvas.addEventListener('pointermove', function (e) {
    track(e.clientX, e.clientY);
    if (!scroll.on) push(1, e.clientX, e.clientY, 0);
  });
  canvas.addEventListener('pointerup', function (e) {
    track(e.clientX, e.clientY);
    push(3, e.clientX, e.clientY, 0);
    e.preventDefault();
  });
  canvas.addEventListener('pointercancel', function (e) {
    push(3, e.clientX, e.clientY, 0);
  });

  var scroll = { on: false, left: 0, cx: 0, cy: 520, last: 0, raf: 0 };
  function clampAxis(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }
  function scrollStep() {
    if (!scroll.on) return;
    if (Math.abs(scroll.left) < 0.5) {
      if (performance.now() - scroll.last > 130) {
        push(3, scroll.cx, scroll.cy, 0);
        scroll.on = false;
        return;
      }
      scroll.raf = requestAnimationFrame(scrollStep);
      return;
    }
    var step = scroll.left > 0 ? Math.min(22, scroll.left)
                               : Math.max(-22, scroll.left);
    scroll.left -= step;
    var r = canvas.getBoundingClientRect();
    var lo = r.height * 0.15, hi = r.height * 0.85;
    scroll.cy = clampAxis(scroll.cy + step, lo, hi);
    push(1, scroll.cx, scroll.cy, 0);
    scroll.raf = requestAnimationFrame(scrollStep);
  }
  canvas.addEventListener('wheel', function (e) {
    e.preventDefault();
    var r = canvas.getBoundingClientRect();
    if (r.height <= 0) return;
    var dy = (e.deltaMode === 1 ? e.deltaY * 16 : e.deltaY);
    scroll.left = clampAxis(scroll.left + dy, -900, 900);
    scroll.last = performance.now();
    if (!scroll.on) {
      scroll.on = true;
      scroll.cx = cur.cx;
      scroll.cy = clampAxis(cur.cy, r.height * 0.15, r.height * 0.85);
      push(2, scroll.cx, scroll.cy, 0);
      if (scroll.raf) cancelAnimationFrame(scroll.raf);
      scroll.raf = requestAnimationFrame(scrollStep);
    } else if (scroll.raf === 0) {
      scroll.raf = requestAnimationFrame(scrollStep);
    }
  }, { passive: false });

  function keyCode(e) {
    switch (e.key) {
      case ' ': return 164;
      case 'ArrowRight': return 163;
      case 'ArrowLeft': return 165;
      case 'ArrowUp': return 115;
      case 'ArrowDown': return 114;
      case 'p': case 'P': return 116;
      case 'Escape': return -1;
      default: return 0;
    }
  }
  window.addEventListener('keydown', function (e) {
    if (e.repeat) return;
    var code = keyCode(e);
    if (code === 0) return;
    e.preventDefault();
    push(4, 0, 0, code);
  }, true);
});

EM_JS(void, web_key_enqueue, (int code), {
  var q = Module.__musicosEvents;
  if (!q) return;
  if (q.length > 256) q.shift();
  q.push([4, 0, 0, code]);
});

EMSCRIPTEN_KEEPALIVE void web_key_push(int code) {
    web_key_enqueue(code);
}

EM_JS(int, web_indev_drain, (int32_t *out, int max), {
  var q = Module.__musicosEvents;
  if (!q || q.length === 0) return 0;
  var n = 0;
  while (q.length && n < max) {
    var e = q.shift();
    var base = (out >> 2) + n * 4;
    HEAP32[base] = e[0];
    HEAP32[base + 1] = e[1];
    HEAP32[base + 2] = e[2];
    HEAP32[base + 3] = e[3];
    n++;
  }
  return n;
});

static void drain_web(void) {
    int n = web_indev_drain(g_events, WEB_EV_MAX);
    uint64_t ts = mp__mono_us();
    for (int i = 0; i < n; i++) {
        int type = g_events[i * 4 + 0];
        int x = g_events[i * 4 + 1];
        int y = g_events[i * 4 + 2];
        int code = g_events[i * 4 + 3];
        MpInputEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.timestamp_us = ts;
        switch (type) {
        case WEB_EV_DOWN:
            g_down = true;
            g_trace.last_us = 0;
            mp__touch_trace_frame(&g_trace, ts);
            ev.kind = MP_IN_PRESS;
            ev.x = x;
            ev.y = y;
            ev.pressed = true;
            mp__iq_push(&g_queue, &ev);
            break;
        case WEB_EV_MOVE:
            if (g_down) mp__touch_trace_frame(&g_trace, ts);
            ev.kind = MP_IN_MOVE;
            ev.x = x;
            ev.y = y;
            ev.pressed = g_down;
            mp__iq_push(&g_queue, &ev);
            break;
        case WEB_EV_UP:
            g_down = false;
            mp__touch_trace_release(&g_trace);
            ev.kind = MP_IN_RELEASE;
            ev.x = x;
            ev.y = y;
            ev.pressed = false;
            mp__iq_push(&g_queue, &ev);
            break;
        case WEB_EV_KEY:
            if (code < 0) {
                g_quit = true;
                ev.kind = MP_IN_QUIT;
            } else {
                ev.kind = MP_IN_KEY;
                ev.keycode = code;
            }
            mp__iq_push(&g_queue, &ev);
            break;
        default:
            break;
        }
    }
}

int mp_input_init(int w, int h) {
    int ui_w = w > 0 ? w : 480;
    int ui_h = h > 0 ? h : 800;
    g_down = false;
    g_quit = false;
    memset(&g_trace, 0, sizeof(g_trace));
    mp__iq_reset(&g_queue);
    web_indev_install(ui_w, ui_h);
    return 0;
}

void mp_input_close(void) {
    g_down = false;
    mp__iq_reset(&g_queue);
}

int mp_input_poll(MpInputEvent *out) {
    if (!out) return 0;
    drain_web();
    return mp__iq_pop(&g_queue, out) ? 1 : 0;
}

void mp_input_set_key_grab(bool on) { (void)on; }
bool mp_input_key_down(int keycode) { (void)keycode; return false; }
int  mp_input_fd(void) { return -1; }
int  mp_input_key_fd(void) { return -1; }

uint32_t mp_input_touch_frames(void) { return g_trace.frames; }

void mp_input_touch_trace(MpTouchTrace *out) {
    if (out) *out = g_trace;
}

bool mp_input_should_quit(void) { return g_quit; }
void mp_input_idle(int ms) { (void)ms; }
