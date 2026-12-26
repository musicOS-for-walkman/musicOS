# musicOS Player — WebAssembly Browser Build

Runs the same 480×800 LVGL UI and playback engine directly in a browser via Emscripten (`make -C player wasm`).

![wasm demo](screenshot.png)

## Build

Install Emscripten (on Arch Linux: `pacman -S emscripten`, toolchain under `/usr/lib/emscripten`):

```sh
cd musicOS

# 1. Cross-compile audio-only FFmpeg and TagLib for WASM (output: .tools/wasm-deps)
JOBS=$(nproc) ./scripts/wasm-deps.sh

# 2. Prepare demo media (3 tracks with cover art; not committed)
LIMIT=3 OFFSET=2 ./scripts/wasm-demo-media.sh "/path/to/Album Dir"

# 3. Generate subset UI font and device bezel frame
./scripts/wasm-font.sh
./scripts/wasm-frame.sh

# 4. Build and serve locally (with COOP/COEP headers)
PATH=/usr/lib/emscripten:$PATH EM_CACHE=$PWD/.tmp/emcache \
    make -C player wasm -j"$(nproc)"
./scripts/wasm-serve.py --port 8111
# Open http://127.0.0.1:8111/
```

Outputs live in `player/dist/`: `index.html`, `index.js`, `index.wasm`, `index.data`, `wasm-audio-worklet.js`, and `frame-zx300.jpg`.

## Features & Controls

- **Device bezel & hardware buttons**: overlays the 480×800 canvas onto a `442×917` NW-ZX300A frame (`SX=63 SY=95 SW=313 SH=522`, kept in sync between `shell.html` and `scripts/wasm-frame.sh`), with transparent side-key hit zones mapped to evdev codes (`Power: 116`, `Vol+/-: 115/114`, `Prev/Play/Next: 165/164/163`). Helper tools `frame-fit.html` and `button-layout.html` assist with recalibrating coordinates.
- **HiDPI (1× / 2×)**: renders at 2× (`960×1600`, scaled via `MUSICOS_SCALE`) on `devicePixelRatio >= 2` displays for crisp text inside the bezel.
- **In-screen boot card**: wraps `fetch()` before Emscripten startup to display real download progress for `index.wasm` (~5.4 MB) and `index.data` (~12 MB), falling back to an indeterminate bar when `Content-Length` is absent.
- **Virtual device panel**: collapsed by default in the bottom-left corner (persisted in `localStorage["musicos.sim.panel"]`). Simulates battery discharge/charge, power-off, USB DAC host connection/streaming, and Bluetooth sink streaming via shared `platform/sim/` backends.
- **Local SD folder mount**: mounts a user-chosen local folder at `/contents_ext/MUSIC` via `showDirectoryPicker()` (or `<input webkitdirectory>` fallback) using on-demand range reads without copying files, persisting directory handles in IndexedDB.

## Deployment Requirements

Deploy the entire `player/dist/` directory (**never** upload the raw `shell.html` template).

### Required HTTP Headers

Because the `-pthread` build relies on `SharedArrayBuffer`, the host **must** send cross-origin isolation headers:

```text
Cross-Origin-Opener-Policy: same-origin
Cross-Origin-Embedder-Policy: require-corp
```

- Serve `.wasm` with `Content-Type: application/wasm` for streaming compilation.
- If using `Content-Security-Policy: sandbox ...`, include `allow-same-origin` or workers and `SharedArrayBuffer` will fail.
- GitHub Pages does not allow custom response headers; use Cloudflare Pages, Netlify, nginx, or Caddy.

### Common Deployment Errors

| Symptom | Cause |
|---|---|
| Blank page containing `{{{ SCRIPT }}}` | Uploaded raw `shell.html` template instead of `player/dist/index.html` |
| `index.js` / `index.wasm` 404 | Only uploaded `index.html` instead of the full `player/dist/` directory |
| Cross-origin isolation error / `DataCloneError` | Missing COOP/COEP headers or CSP `sandbox` without `allow-same-origin` |

## File Map

| File | Role |
|---|---|
| `shell.html` | Page shell: device bezel, boot progress card, hardware key zones, collapsible sim panel |
| `audio.js` / `wasm-audio-worklet.js` | Main-thread AudioContext setup and AudioWorklet shared-ring PCM consumer |
| `out_web.c` | `AudioOutputOps` implementation feeding the worklet ring |
| `input_web.c` | Platform DOM pointer/wheel/keyboard input driver |
| `present_sdl2.c` | SDL2 canvas presenter for WASM |
| `sdcard.js` / `sd_web.c` | Read-only shadow filesystem for local folder mounting |
| `unistring_shim.c` | Lightweight ASCII casefold shim replacing `libunistring` |
| `frame-fit.html` / `button-layout.html` | Optional alignment tools for bezel and side-key coordinates |

## Known Limitations

- Subset UI font may miss uncommon CJK track names unless rebuilt with a broader font.
- Primarily tested on Chromium-based browsers; Safari and Firefox are untested.
