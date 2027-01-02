#!/usr/bin/env python3
"""Generate the outline icon faces (icons.c, icons_2x.c).

One set of outline icons on a 24-unit grid, drawn for musicOS, under the code
points of the LV_SYMBOL_* they replace: every `ui_label_new(..., LV_SYMBOL_X,
ui_icon(n), ...)` keeps working.  A symbol without a drawing falls back to the
Montserrat face of the same size.

Each path is (data, filled, stroked).  Needs Pillow only.
Run from anywhere:  python3 player/frontends/lvgl/ui/fonts/gen-icons.py
"""
import math
import re
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
GRID = 24
STROKE = 2.0
SS = 8                       # supersampling

PATHS = {
    "note": [("M9 17.5 V6 L19 4 V15.5", 0, 1),
        ("M4 17.5a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0 -5 0Z", 1, 1),
        ("M14 15.5a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0 -5 0Z", 1, 1)],
    "play": [("M7 4.2 V19.8 L20 12 Z", 1, 0)],
    "pause": [("M7 4.5h2.2a1 1 0 0 1 1 1v13a1 1 0 0 1 -1 1h-2.2a1 1 0 0 1 -1 -1v-13a1 1 0 0 1 1 -1Z", 1, 0),
        ("M14.8 4.5h2.2a1 1 0 0 1 1 1v13a1 1 0 0 1 -1 1h-2.2a1 1 0 0 1 -1 -1v-13a1 1 0 0 1 1 -1Z", 1, 0)],
    "prev": [("M19 5 V19 L8.5 12 Z", 1, 0),
        ("M5.8 5h1a0.8 0.8 0 0 1 0.8 0.8v12.4a0.8 0.8 0 0 1 -0.8 0.8h-1a0.8 0.8 0 0 1 -0.8 -0.8v-12.4a0.8 0.8 0 0 1 0.8 -0.8Z", 1, 0)],
    "next": [("M5 5 V19 L15.5 12 Z", 1, 0),
        ("M17.2 5h1a0.8 0.8 0 0 1 0.8 0.8v12.4a0.8 0.8 0 0 1 -0.8 0.8h-1a0.8 0.8 0 0 1 -0.8 -0.8v-12.4a0.8 0.8 0 0 1 0.8 -0.8Z", 1, 0)],
    "queue": [("M4 6 H20 M4 11 H20 M4 16 H12", 0, 1),
        ("M16 14.5 V20.5 L21 17.5 Z", 1, 1)],
    "folder": [("M3 7 A1.5 1.5 0 0 1 4.5 5.5 H9.5 L11.5 8 H19.5 A1.5 1.5 0 0 1 21 9.5 V17 A1.5 1.5 0 0 1 19.5 18.5 H4.5 A1.5 1.5 0 0 1 3 17 Z", 0, 1)],
    "usb": [("M12 20 V4 M9 7 L12 3.5 L15 7 M12 16 L6.5 12.5 V9.5 M12 13.5 L17.5 11 V8", 0, 1),
        ("M10.2 19.5a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0 -3.6 0Z", 1, 1)],
    "power": [("M12 3.5 V11.5", 0, 1),
        ("M7 6.5 A8 8 0 1 0 17 6.5", 0, 1)],
    "sync": [("M4.5 11 A7.6 7.6 0 0 1 18.5 8 M19 3.8 V8.3 H14.5", 0, 1),
        ("M19.5 13 A7.6 7.6 0 0 1 5.5 16 M5 20.2 V15.7 H9.5", 0, 1)],
    "check": [("M5 12.5 L10 17.5 L19.5 7", 0, 1)],
    "plus": [("M12 5 V19 M5 12 H19", 0, 1)],
    "minus": [("M5 12 H19", 0, 1)],
    "close": [("M6 6 L18 18 M18 6 L6 18", 0, 1)],
    "wifi": [("M3 9.5 A13 13 0 0 1 21 9.5 M6.2 13 A8.4 8.4 0 0 1 17.8 13 M9.3 16.3 A4 4 0 0 1 14.7 16.3", 0, 1),
        ("M10.7 19.3a1.3 1.3 0 1 0 2.6 0a1.3 1.3 0 1 0 -2.6 0Z", 1, 1)],
    "eye": [("M2.5 12 C5.5 7 8.5 5.5 12 5.5 S18.5 7 21.5 12 C18.5 17 15.5 18.5 12 18.5 S5.5 17 2.5 12 Z", 0, 1),
        ("M9 12a3 3 0 1 0 6 0a3 3 0 1 0 -6 0Z", 0, 1)],
    "hidden": [("M2.5 12 C5.5 7 8.5 5.5 12 5.5 S18.5 7 21.5 12 C18.5 17 15.5 18.5 12 18.5 S5.5 17 2.5 12 Z M4.5 20 L19.5 4", 0, 1)],
    "edit": [("M4.5 19.5 L5.5 15 L16 4.5 L19.5 8 L9 18.5 Z M13.5 7 L17 10.5", 0, 1)],
    "trash": [("M4.5 7 H19.5 M9.5 7 V4.5 H14.5 V7 M6.5 7 L7.3 19.5 H16.7 L17.5 7 M10.2 11 V15.5 M13.8 11 V15.5", 0, 1)],
    "save": [("M12 4 V14.5 M7.5 10.5 L12 15 L16.5 10.5 M4.5 19.5 H19.5", 0, 1)],
    "back": [("M15 5 L8 12 L15 19", 0, 1)],
    "forward": [("M9 5 L16 12 L9 19", 0, 1)],
    "down": [("M5 9 L12 16 L19 9", 0, 1)],
    "up": [("M5 15 L12 8 L19 15", 0, 1)],
    "bluetooth": [("M7 7.5 L17 16.5 L12 21 V3 L17 7.5 L7 16.5", 0, 1)],
    "volume": [("M4 9.5 V14.5 H7.5 L12 18.5 V5.5 L7.5 9.5 Z", 1, 1),
        ("M15.5 9 A4.5 4.5 0 0 1 15.5 15 M18 6 A8.5 8.5 0 0 1 18 18", 0, 1)],
    "shuffle": [("M3 7 H7 L16 17 H20", 0, 1),
        ("M3 17 H7 L10 13.7", 0, 1),
        ("M13 10.3 L16 7 H20", 0, 1),
        ("M17.5 4 L20.8 7 L17.5 10", 0, 1),
        ("M17.5 14 L20.8 17 L17.5 20", 0, 1)],
    "repeat": [("M5 11 V9 A3 3 0 0 1 8 6 H19 M16 3 L19 6 L16 9", 0, 1),
        ("M19 13 V15 A3 3 0 0 1 16 18 H5 M8 15 L5 18 L8 21", 0, 1)],
    "settings": [("M8.8 12a3.2 3.2 0 1 0 6.4 0a3.2 3.2 0 1 0 -6.4 0Z", 0, 1),
        ("M12 3 V6 M12 18 V21 M3 12 H6 M18 12 H21 M5.6 5.6 L7.8 7.8 M16.2 16.2 L18.4 18.4 M5.6 18.4 L7.8 16.2 M16.2 7.8 L18.4 5.6", 0, 1)],
    "storage": [("M6 4 H14.5 L18.5 8 V18.5 A1.5 1.5 0 0 1 17 20 H7 A1.5 1.5 0 0 1 5.5 18.5 V4.5 Z M9 4.5 V8 M12 4.5 V8", 0, 1)],
    "waveform": [("M3 12 H5.5 M8 8 V16 M11.3 5 V19 M14.6 9 V15 M18 6.5 V17.5 M20.8 12 H21", 0, 1)],
    "cassette": [("M5 5.5h14a2 2 0 0 1 2 2v9a2 2 0 0 1 -2 2h-14a2 2 0 0 1 -2 -2v-9a2 2 0 0 1 2 -2Z", 0, 1),
        ("M6.5 12a2 2 0 1 0 4 0a2 2 0 1 0 -4 0Z", 0, 1),
        ("M13.5 12a2 2 0 1 0 4 0a2 2 0 1 0 -4 0Z", 0, 1),
        ("M10.5 12 H13.5", 0, 1)],
    "stop": [("M7.5 6h9a1.5 1.5 0 0 1 1.5 1.5v9a1.5 1.5 0 0 1 -1.5 1.5h-9a1.5 1.5 0 0 1 -1.5 -1.5v-9a1.5 1.5 0 0 1 1.5 -1.5Z", 1, 0)],
    "warning": [("M12 4 L21 19.5 H3 Z M12 10 V13.8", 0, 1),
        ("M10.8 16.6a1.2 1.2 0 1 0 2.4 0a1.2 1.2 0 1 0 -2.4 0Z", 1, 0)],
    "image": [("M5 5h14a1.5 1.5 0 0 1 1.5 1.5v11a1.5 1.5 0 0 1 -1.5 1.5h-14a1.5 1.5 0 0 1 -1.5 -1.5v-11a1.5 1.5 0 0 1 1.5 -1.5Z", 0, 1),
        ("M4 16.5 L9 11.5 L13 15.5 L15.5 13 L20 17", 0, 1),
        ("M14.2 9a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0Z", 1, 0)],
    "file": [("M6 3.5 H14 L18.5 8 V20.5 H6 Z M14 3.5 V8 H18.5", 0, 1)],
    "locate": [("M20 4 L4 11 L11.5 12.5 L13 20 Z", 0, 1)],
    "drop": [("M12 3.5 C8.5 8 6 11 6 14.5 A6 6 0 0 0 18 14.5 C18 11 15.5 8 12 3.5 Z", 0, 1)],
    "drive": [("M3.5 13 L6.5 5.5 H17.5 L20.5 13 V18.5 H3.5 Z M3.5 13 H20.5", 0, 1),
        ("M15.8 15.8a1 1 0 1 0 2 0a1 1 0 1 0 -2 0Z", 1, 0)],
    "home": [("M4 11.5 L12 4.5 L20 11.5 M6 10 V19.5 H18 V10", 0, 1)],
    "charge": [("M13.5 3 L5.5 13.5 H11 L10 21 L18.5 10 H13 Z", 1, 0)],
    "battery": [("M4 7.5h13.5a1.5 1.5 0 0 1 1.5 1.5v6a1.5 1.5 0 0 1 -1.5 1.5h-13.5a1.5 1.5 0 0 1 -1.5 -1.5v-6a1.5 1.5 0 0 1 1.5 -1.5Z M21.7 10.7 V13.3", 0, 1),
        ("M5.3 10.3 H16.2 V13.7 H5.3 Z", 1, 0)],
    "lines": [("M4 7 H20 M4 12 H20 M4 17 H20", 0, 1)],
    "brightness": [("M8.2 12a3.8 3.8 0 1 0 7.6 0a3.8 3.8 0 1 0 -7.6 0Z", 0, 1),
        ("M12 2.8 V4.6 M12 19.4 V21.2 M2.8 12 H4.6 M19.4 12 H21.2 M5.5 5.5 L6.8 6.8 M17.2 17.2 L18.5 18.5 M5.5 18.5 L6.8 17.2 M17.2 6.8 L18.5 5.5", 0, 1)],
    "clock": [("M3.5 12a8.5 8.5 0 1 0 17 0a8.5 8.5 0 1 0 -17 0Z", 0, 1),
        ("M12 7 V12.3 L15.5 14.5", 0, 1)],
    "info": [("M3.5 12a8.5 8.5 0 1 0 17 0a8.5 8.5 0 1 0 -17 0Z M12 11 V16.5", 0, 1),
        ("M10.8 7.8a1.2 1.2 0 1 0 2.4 0a1.2 1.2 0 1 0 -2.4 0Z", 1, 0)],
    "equalizer": [("M6 4 V20 M12 4 V20 M18 4 V20 M3.8 15 H8.2 M9.8 8.5 H14.2 M15.8 13 H20.2", 0, 1)],
    "album": [("M3.5 12a8.5 8.5 0 1 0 17 0a8.5 8.5 0 1 0 -17 0Z", 0, 1),
        ("M9.6 12a2.4 2.4 0 1 0 4.8 0a2.4 2.4 0 1 0 -4.8 0Z", 0, 1)],
    "artist": [("M8 8.2a4 4 0 1 0 8 0a4 4 0 1 0 -8 0Z", 0, 1),
        ("M4.5 20 C4.5 16.2 7.8 14.6 12 14.6 S19.5 16.2 19.5 20", 0, 1)],
    "star": [("M12 3.6 L14.6 9 L20.5 9.8 L16.2 13.9 L17.3 19.8 L12 16.9 L6.7 19.8 L7.8 13.9 L3.5 9.8 L9.4 9 Z", 0, 1)],
    "grid": [("M4.5 4.5 H10 V10 H4.5 Z", 0, 1), ("M14 4.5 H19.5 V10 H14 Z", 0, 1),
        ("M4.5 14 H10 V19.5 H4.5 Z", 0, 1), ("M14 14 H19.5 V19.5 H14 Z", 0, 1)],
    "headphones": [("M4.5 15 V12 A7.5 7.5 0 0 1 19.5 12 V15", 0, 1),
        ("M5 13.5h0.7a1.8 1.8 0 0 1 1.8 1.8v3.4a1.8 1.8 0 0 1 -1.8 1.8h-0.7a1.8 1.8 0 0 1 -1.8 -1.8v-3.4a1.8 1.8 0 0 1 1.8 -1.8Z", 1, 1),
        ("M18.3 13.5h0.7a1.8 1.8 0 0 1 1.8 1.8v3.4a1.8 1.8 0 0 1 -1.8 1.8h-0.7a1.8 1.8 0 0 1 -1.8 -1.8v-3.4a1.8 1.8 0 0 1 1.8 -1.8Z", 1, 1)],
    "shift": [("M12 4 L20 12 H15.5 V19.5 H8.5 V12 H4 Z", 0, 1)],
    "delete": [("M9 5.5 H20 V18.5 H9 L3.5 12 Z M12 9.5 L17 14.5 M17 9.5 L12 14.5", 0, 1)],
    "volume-low": [("M4 9.5 V14.5 H7.5 L12 18.5 V5.5 L7.5 9.5 Z", 1, 1),
        ("M15.5 9 A4.5 4.5 0 0 1 15.5 15", 0, 1)],
    "mute": [("M4 9.5 V14.5 H7.5 L12 18.5 V5.5 L7.5 9.5 Z", 1, 1),
        ("M16 9.5 L21 14.5 M21 9.5 L16 14.5", 0, 1)],
}

# LV_SYMBOL_* code point -> drawing; our own additions start at U+E000
# (UI_ICON_* in ui_fonts.h).
GLYPHS = {
    0xE000: "cassette",   # UI_ICON_CASSETTE
    0xE001: "brightness", # UI_ICON_BRIGHTNESS
    0xE002: "clock",      # UI_ICON_CLOCK
    0xE003: "info",       # UI_ICON_INFO
    0xE004: "equalizer",  # UI_ICON_EQUALIZER
    0xE005: "album",      # UI_ICON_ALBUM
    0xE006: "artist",     # UI_ICON_ARTIST
    0xE007: "star",       # UI_ICON_STAR
    0xE008: "grid",       # UI_ICON_GRID
    0xE009: "headphones", # UI_ICON_HEADPHONES
    0xE00A: "shift",      # UI_ICON_SHIFT
    0xF001: "note",       # AUDIO
    0xF008: "waveform",   # VIDEO (the visualizer)
    0xF00B: "queue",      # LIST
    0xF00C: "check",      # OK
    0xF00D: "close",      # CLOSE
    0xF011: "power",      # POWER
    0xF013: "settings",   # SETTINGS
    0xF015: "home",       # HOME
    0xF01C: "drive",      # DRIVE
    0xF021: "sync",       # REFRESH
    0xF026: "mute",       # MUTE
    0xF027: "volume-low", # VOLUME_MID
    0xF028: "volume",     # VOLUME_MAX
    0xF03E: "image",      # IMAGE
    0xF043: "drop",       # TINT
    0xF048: "prev",       # PREV
    0xF04B: "play",       # PLAY
    0xF04C: "pause",      # PAUSE
    0xF04D: "stop",       # STOP
    0xF051: "next",       # NEXT
    0xF053: "back",       # LEFT
    0xF054: "forward",    # RIGHT
    0xF067: "plus",       # PLUS
    0xF068: "minus",      # MINUS
    0xF06E: "eye",        # EYE_OPEN
    0xF070: "hidden",     # EYE_CLOSE
    0xF071: "warning",    # WARNING
    0xF074: "shuffle",    # SHUFFLE
    0xF077: "up",         # UP
    0xF078: "down",       # DOWN
    0xF079: "repeat",     # LOOP
    0xF07B: "folder",     # DIRECTORY
    0xF0C7: "save",       # SAVE
    0xF0C9: "lines",      # BARS
    0xF0E7: "charge",     # CHARGE
    0xF124: "locate",     # GPS
    0xF15B: "file",       # FILE
    0xF1EB: "wifi",       # WIFI
    0xF240: "battery",    # BATTERY_FULL
    0xF287: "usb",        # USB
    0xF293: "bluetooth",  # BLUETOOTH
    0xF2ED: "trash",      # TRASH
    0xF304: "edit",       # EDIT
    0xF55A: "delete",     # BACKSPACE
    0xF7C2: "storage",    # SD_CARD
}
# These sit at a line's edge, so they take less room than a full square.
NARROW = {"back": 0.625, "forward": 0.625}
HERO = (0xF04B, 0xF04C)      # the big Pause screen

# px: (line height, base line, fallback) - the metrics of the faces these
# replace, so nothing on a page moves.
FACES = {
    14: (16, 3, "montserrat_14"), 16: (18, 3, "montserrat_16"),
    20: (22, 4, "montserrat_20"), 24: (27, 5, "montserrat_24"),
    28: (30, 5, "montserrat_28"), 32: (35, 6, "montserrat_32"),
    40: (44, 8, "montserrat_40"), 60: (66, 11, "montserrat_48"),
    48: (52, 9, "montserrat_48"), 56: (58, 8, "montserrat_48"),
    64: (66, 9, "montserrat_48"), 80: (82, 11, "montserrat_48"),
    120: (132, 22, "montserrat_48"),
}
FILES = {"icons.c": (14, 16, 20, 24, 28, 32, 40, 60),
         "icons_2x.c": (48, 56, 64, 80, 120)}


def arc(x1, y1, rx, ry, rot, large, sweep, x2, y2):
    """SVG endpoint arc as points (rotation is never used here)."""
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    lam = dx * dx / (rx * rx) + dy * dy / (ry * ry)
    if lam > 1:
        rx, ry = rx * math.sqrt(lam), ry * math.sqrt(lam)
    num = rx * rx * ry * ry - rx * rx * dy * dy - ry * ry * dx * dx
    k = math.sqrt(max(0, num) / (rx * rx * dy * dy + ry * ry * dx * dx))
    if large == sweep:
        k = -k
    cx1, cy1 = k * rx * dy / ry, -k * ry * dx / rx
    cx, cy = cx1 + (x1 + x2) / 2, cy1 + (y1 + y2) / 2
    a = math.atan2((dy - cy1) / ry, (dx - cx1) / rx)
    b = math.atan2((-dy - cy1) / ry, (-dx - cx1) / rx)
    if sweep and b < a:
        b += 2 * math.pi
    if not sweep and b > a:
        b -= 2 * math.pi
    n = 48
    return [(cx + rx * math.cos(a + (b - a) * i / n),
             cy + ry * math.sin(a + (b - a) * i / n)) for i in range(1, n + 1)]


def flatten(d):
    """SVG path data -> [(points, closed)]"""
    tok = re.findall(r"[A-Za-z]|-?\d*\.?\d+", d)
    subs, pts, i, x, y, cmd = [], [], 0, 0.0, 0.0, ""

    def take(n):
        nonlocal i
        v = [float(t) for t in tok[i:i + n]]
        i += n
        return v

    while i < len(tok):
        if tok[i].isalpha():
            cmd = tok[i]
            i += 1
        rel = cmd.islower()
        ox, oy = (x, y) if rel else (0, 0)
        c = cmd.upper()
        if c == "M":
            if len(pts) > 1:
                subs.append((pts, False))
            a, b = take(2)
            x, y = a + ox, b + oy
            pts = [(x, y)]
            cmd = "l" if rel else "L"
            continue
        if c == "Z":
            subs.append((pts, True))
            x, y = pts[0]
            pts = [(x, y)]
            continue
        if c == "L":
            a, b = take(2)
            new = [(a + ox, b + oy)]
        elif c == "H":
            new = [(take(1)[0] + ox, y)]
        elif c == "V":
            new = [(x, take(1)[0] + oy)]
        elif c == "A":
            rx, ry, rot, large, sweep, a, b = take(7)
            new = arc(x, y, rx, ry, rot, bool(large), bool(sweep), a + ox, b + oy)
        elif c in "CS":
            v = take(6 if c == "C" else 4)
            p = [(v[k] + ox, v[k + 1] + oy) for k in range(0, len(v), 2)]
            if c == "S":
                p.insert(0, (2 * x - ctl[0], 2 * y - ctl[1]))
            ctl = p[1]
            new = []
            for k in range(1, 33):
                t, u = k / 32, 1 - k / 32
                new.append(tuple(u**3 * s + 3 * u * u * t * q + 3 * u * t * t * r + t**3 * e
                                 for s, q, r, e in zip((x, y), *p)))
        else:
            raise ValueError(cmd)
        pts += new
        x, y = new[-1]
    if len(pts) > 1:
        subs.append((pts, False))
    return subs


def render(name, px, stroke=STROKE):
    """The icon as an px by px alpha image."""
    k = px * SS / GRID
    big = Image.new("L", (px * SS, px * SS), 0)
    dr = ImageDraw.Draw(big)
    r = stroke * k / 2
    for data, filled, stroked in PATHS[name]:
        for pts, closed in flatten(data):
            p = [(a * k, b * k) for a, b in pts]
            if filled:
                dr.polygon(p, fill=255)
            if stroked:
                line = p + [p[0]] if closed else p
                for (ax, ay), (bx, by) in zip(line, line[1:]):
                    n = math.hypot(bx - ax, by - ay)
                    if n:
                        ux, uy = (by - ay) / n * r, (ax - bx) / n * r
                        dr.polygon([(ax + ux, ay + uy), (bx + ux, by + uy),
                                    (bx - ux, by - uy), (ax - ux, ay - uy)], fill=255)
                for a, b in line:
                    dr.ellipse((a - r, b - r, a + r, b + r), fill=255)
    return big.resize((px, px), Image.BOX)


def face(px):
    line, base, fallback = FACES[px]
    codes = HERO if px in (60, 120) else sorted(GLYPHS)
    data, dsc = bytearray(), []
    for cp in codes:
        name = GLYPHS[cp]
        im = render(name, px).point(lambda v: (v * 15 + 127) // 255)
        x0, y0, x1, y1 = im.getbbox()
        nib = list(im.crop((x0, y0, x1, y1)).tobytes())
        dsc.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, "
                   ".ofs_x = %d, .ofs_y = %d}" % (
                       len(data), round(px * 16 * NARROW.get(name, 1)), x1 - x0, y1 - y0,
                       x0 - round(px * (1 - NARROW.get(name, 1)) / 2),
                       px - y1 - round(px / 8)))
        nib += [0] * (len(nib) & 1)
        data += bytes(a << 4 | b for a, b in zip(nib[::2], nib[1::2]))
    first = codes[0]
    rows = "\n".join("    " + ",".join(str(b) for b in data[i:i + 32]) + ","
                     for i in range(0, len(data), 32))
    n = f"ui_icons_{px}"
    return f"""
/* {px} px */
static const uint8_t bitmap_{px}[] = {{
{rows}
}};
static const lv_font_fmt_txt_glyph_dsc_t glyphs_{px}[] = {{
    {{0}},
{(","+chr(10)).join(dsc)}
}};
static const uint16_t codes_{px}[] = {{{",".join(str(c - first) for c in codes)}}};
static const lv_font_fmt_txt_cmap_t cmap_{px} = {{
    .range_start = 0x{first:X}, .range_length = {codes[-1] - first + 1}, .glyph_id_start = 1,
    .unicode_list = codes_{px}, .list_length = {len(codes)},
    .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY,
}};
static const lv_font_fmt_txt_dsc_t dsc_{px} = {{
    .glyph_bitmap = bitmap_{px}, .glyph_dsc = glyphs_{px}, .cmaps = &cmap_{px},
    .cmap_num = 1, .bpp = 4,
}};
const lv_font_t {n} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {line}, .base_line = {base}, .subpx = LV_FONT_SUBPX_NONE,
    .dsc = &dsc_{px}, .fallback = &lv_font_{fallback},
}};
"""


def main():
    for name, sizes in FILES.items():
        text = (f"/* {name} - outline icons, generated by gen-icons.py; do not edit. */\n"
                '#include "lvgl/lvgl.h"\n' + "".join(face(px) for px in sizes))
        (HERE / name).write_text(text)
        print(name, len(text))


if __name__ == "__main__":
    main()
