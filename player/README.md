# musicOS player — native player (NW-ZX300A / NW-WM1A)

Native LVGL 9.6 player for the 480×800 NW-ZX300A and 480×854 NW-WM1A. It runs from the musicOS Buildroot rootfs, owns the framebuffer/EGL presenter and Mali-450 GPU scene compositors, drives ALSA `hw:0,0` (CXD3778GF S-Master HX) plus BlueZ/BlueALSA and UAC2 gadget audio, and plays an on-device SQLite music library without Sony's userland.

The same codebase builds the split ARM stack (`musicosd` daemon + `musicos-shell` LVGL frontend + `musicos-ui-classic` + `musicos-airplayd` + `musicos-launcher` / `musicos-ctl`), a Linux/macOS **desktop debug harness** (`make host`, see [Desktop debug build](#desktop-debug-build-linuxmacos)), and a browser **WebAssembly build** (`make wasm`, see [WebAssembly experience build](#webassembly-experience-build)).

For user guides and UI screenshots, see **https://musicos.ntzyz.io/guide/music-library-playback**.

## Licensing

Original musicOS-authored player code is **GPL-3.0-or-later** except for the **MIT** [Frontend SDK](sdk/LICENSE), [shared wire layer](shared/wire/LICENSE) and separately licensed third-party material. The [IPC protocol specification](../docs/frontend-protocol.md) and its original embedded examples are also MIT. Independent clients may statically link both SDK archives under MIT, including in proprietary applications. The native and reference frontends remain GPL-covered. A narrow GPLv3 section 7 permission covers linking GPL-covered code with the Sony Walkman graphics implementation, not redistribution of proprietary Sony assets. See [license](LICENSE.md), [exception](LICENSE-EXCEPTION.md), [scope map](../LICENSE.md) and [distribution guidance](../THIRD_PARTY_NOTICES.md).

## Current features

- **Home & Navigation**:
  - Three pull-gesture breakpoints (`compact` / `expanded` / `mini` at `0 / -1 / +1`), pull-up main menu (`Library`, `Playlists`, `Files`, `Now Playing`, `Equalizer`, `Visualizer`, `Bluetooth`, `Bluetooth Receiver`, `USB DAC`, `Settings`), single-layer snapshot slide transitions, and global status bar.
  - GPU scene compositing (`gpu_home`, `gpu_browser`, `gpu_panel`, `gpu_draw`) configurable live via `Settings → Display → Hardware Acceleration` (`/opt3/musicOS/data/display.conf`), dark/light theme (`/opt3/musicOS/data/theme.conf`), and FreeType fallback font chain with optional stock Sony font priority (`/opt3/musicOS/data/font.conf`).
- **Library, Browsers & Session**:
  - SQLite v3 index (`/opt3/musicOS/data/library.db`) + background scanner across `/contents/Music` and `/contents_ext/MUSIC`, TagLib multi-value `ARTISTS` + libunistring NFKC/casefold identities, `.musicos_rc` directory ignore + folder action/stats sheet, `.m3u` index/rename/delete/append, album and artist texts from `album.nfo` / `artist.nfo` beside the music, Lanczos-3 JPEG/PNG cover thumbnails (`MTC2` disk cache), leaf-page shuffle, long-press song-info sheet with artist/album origin jump, and two-phase session + queue/shuffle seed restore (`session.{conf,state,queue}`).
- **Audio, Volume, Loudness, EQ & Mix**:
  - Native ALSA `hw:0,0` output (44.1–192 kHz, S16/S24/S32 bit-depth ladder, audible-position pause/seek, same-spec gapless), dual-jack SE/BTL route priority (`jack status se`/`btl`) with unplug auto-pause and high-gain volume halving.
  - Unified 0..120 raw DAC volume scale (`/opt3/musicOS/data/volume.conf`), 121-point step calibration (`volume_cal_*.conf`), BS.1770-4 lazy LUFS loudness normalization with per-route targets (`loudness.db` + `audio.conf`), and per-route trim ownership.
  - **Local + External Mix Mode**: `audio/mix.c` owns a shared 96 kHz / S32_LE `hw:0,0` session summing resampled local playback with USB DAC or BT Sink audio, controlled from the full-screen 3-fader volume/mix popup (`page/volume.c`).
  - **5-Band Hardware PEQ** (`eq/`): simple/pro views, RBJ→Q37 40-bit tone table builder, `/proc/icx_audio_cxd3778gf_data/tct_sg` + `/proc/cxd3778gf_tone_apply` worker with stock backup, numeric/text pads, and per-headphone profiles.
- **External Audio, USB & Power**:
  - **USB DAC** (`usbdac/`): UAC2 `NETLINK_UAC2` S32 capture → `hw:0,0`, mix session, or A2DP source bridge, 10–160 ms buffer presets (default 80 ms), scope/meters, and crash recovery guard; **USB Mass Storage** (`Settings → USB Mode → USB Mass Storage`) exports writable SD + writable `p29` internal storage (falling back to read-only if busy).
  - **Bluetooth Source & Sink** (`bt/`, `btsink/`): BlueZ 5.79 + BlueALSA 4.3.1 (SBC/AAC/LDAC), fixed negotiated-rate source resampling (ADR-0076), per-device `BT_Addr` via `0xFC1A` (ADR-0064), A2DP sink jitter buffer + ±0.5% drift resampler (ADR-0037), AVRCP metadata & unified volume (ADR-0038, ADR-0086), and disconnect-on-exit (ADR-0068).
  - **Power & Diagnostics** (`power*.c`, `settings/`): `ACTIVE → DIM → SCREEN_OFF` with `MTKFB_POWEROFF` (ADR-0050), 3-mode CPU lock (`perf_mode`, ADR-0074), screen-off playback CPU ladder, 12 h idle shutdown, low-battery shutdown (ADR-0028), read-only NVP device details, log tail viewer, and 77.5 Hz evdev touch test.

## Media architecture

`media.c` is the single codec/container boundary (`media_probe`, `media_decode_open`, `media_decode_open_tone`, `media_decode_read`, `media_decode_seek`, `media_export_cover`), feeding interleaved full-scale `int32_t` frames into `audio/`:

- **Solo local playback**: `decoder.c` → 1 s `int32` FIFO → `writer.c` → `AudioOutputOps` (`out_alsa.c` on device with explicit `snd_pcm_hw_params` for S16_LE/S24_LE/S32_LE and exact sample rate; `out_sdl.c` on host; `wasm/out_web.c` on web). For A2DP source (`bluealsa:DEV=...`), `decoder.c` resamples every track to the negotiated codec rate so track changes keep the A2DP transport open (ADR-0076).
- **Mix mode (`mix_enabled=1`, ADR-0091)**: `audio/mix.c` owns `hw:0,0` (default 96 kHz / S32_LE) so `decoder.c` (`MIX_SRC_LOCAL`) and `usbdac/uac_stream.c` or `btsink/backend.c` (`MIX_SRC_EXTERNAL`) push into independent rings with per-source Q20 faders/mutes without interrupting each other on pause/seek/stop.
- **Visualizer tap**: `audio/tap.c` publishes a 32768-frame writer-side stereo S16 ring (`audio_read_pcm_stereo()`) consumed by `visualizer/` (Scope+VU, 8192-pt FFT, landscape Cassette).

## Media library

`library/` (`library.c`, `scan.c`, `store.c`, `order.c`, `dirconfig.c`) owns the SQLite cache (`user_version=3`) and low-priority background reconcile scanner; UI pages read only the in-memory `Library` snapshot and bind 12/14-row virtualised pools (`ui/ui_list.c`) or GPU row atlases (`ui/gpu_browser.c`). See `../docs/library-metadata.md` for schema, multi-artist `ARTISTS` / MBID identity rules, `.m3u` indexing, and `.musicos_rc` ignore semantics.

## Build

Prerequisites for ARMv7 device binaries:

- Buildroot toolchain & staging under `../out/musicos/` (`libtag.so`, `libunistring.so`, `libfreetype.so`, FFmpeg, ALSA, Gio/GLib)
- LVGL 9.6.0 fetched via `make fetch`
- EGL/GLES link stubs auto-generated by `../scripts/gen-egl-stub.sh` (runtime loads `/system/lib/libEGL.so` + `libGLESv2.so`, ADR-0049)

```sh
cd musicOS/player
make fetch
make -j8                            # ZX300A split stack: daemon, launcher-dev, shell-dev, ctl-dev
make DEVICE=wm1a -j8                # WM1A (480x854) split stack
make wasm                           # browser shell (in-process daemon + real RpcServer)

# Host unit & integration tests:
make audio-test && ./audio_test
make mix-test && ./mix_test
make mix-engine-test && ./mix_engine_test
make power-test && ./power_test
make eq-test && ./eq_test
make queue-order-test && ./queue_order_test
make volume-test && ./volume_test
make volume-cal-test && ./volume_cal_test
make loudness-test && ./loudness_test
make loudness-target-test && ./loudness_target_test
make tone-test && ./tone_test
make jack-test && ./jack_test
make sink-test && ./sink_test
make visualizer-test && ./visualizer_test
make display-config-test && ./display_config_test
make settings-test && ./settings_test       # declarative settings registry
make json-test && ./json_test               # control-plane JSON codec
make daemon-host && make ctl                # musicosd-host + musicos-ctl
make ctl-test                               # CLI contract: raw METHOD/--events + --status/--watch
make sdk-dev                                # ARM libmusicos_frontend.a (cross build)
make ctl-dev                                # ARM musicos-ctl (frontend SDK + wire only)
make rpc-test                               # two-process control-plane E2E
make rpc-inproc-test                        # same protocol suite over AF_UNIX + inproc
make mf-test                                # libmusicos_frontend.a: dual channel + fd fault injection
make mf-leak-test                           # 4096 tracks x 30 resyncs under ASan/LSan
make lint                                   # arch-check A1–A15 (builds the SDK/wire archives first)
make launcher-test                          # crash/fallback/SIGUSR1 + real shell<->ui-ref hot switch
make shell-ui && make shell-audit           # split LVGL frontend + forbidden-library audit
make ui-ref                                 # reference frontend (SDK only, no LVGL)
make ui-ref-dev                             # ARM musicos-ui-ref (fbdev/EGL present)
make ref-test                               # reference frontend smoke (SKIP without display)
make ref-audit                              # ui-ref A13/A14 + DT_NEEDED zero-exemption gate
make tap-test                               # SHM PCM ring (publisher/reader/wrap)
make shell-dev                              # ARM musicos-shell (device frontend)
make shell-render-test                      # daemon+shell render smoke (SKIP without display)
make daemon                                 # device musicosd (ARM, no LVGL/EGL)
make artwork-test && ./artwork_test         # JPEG/PNG cover pipeline
```

## Control-plane CLI (`musicos-ctl`)

The CLI links `libmusicos_frontend.a` + `libmusicos_wire.a` only (no legacy client, no
`compat_shim/`, no core archive) and speaks to `musicosd` through the same protocol engine any
frontend uses:

```sh
./musicos-ctl system.info                         # raw JSON request -> result object
./musicos-ctl volume.set '{"value":40}'           # raw mutation (session_generation/op_id injected)
./musicos-ctl --events 1500                       # raw event dump: "<event> <data>" per line
./musicos-ctl --status                            # committed MfView as one JSON document
./musicos-ctl --watch                             # typed MfEvent stream until SIGINT/SIGTERM
./musicos-ctl --watch 5000                        # ... for 5 s
```

`-s SOCK` selects a non-default endpoint; `$MUSICOS_SOCK` / `$XDG_RUNTIME_DIR` are honoured, and the
device build defaults to `/run/musicos/core.sock`. `--status` and `--watch` are read-only
(`observer`); the raw `METHOD` path keeps the pre-SDK `controller` role and output/error contract
that `launcher-test`, `shell-render-test`, `e04-budget-test` and the device scripts rely on.
`make ctl-test` exercises all four modes against a live `musicosd-host`.


## Reference frontend (`musicos-ui-ref`)

`player/frontends/ref/` is the ADR-0100 Phase 2b proof that `libmusicos_frontend.a` is a replaceable
frontend boundary, not a renamed copy of the old UI: it links only the SDK, `libmusicos_wire.a` and
the shared `present` platform layer, contains **no `compat_shim/`, no `player/ui/` and no LVGL**, and
paints the panel with the boot UI's 8x16 bitmap font.

```sh
make ui-ref            # ./musicos-ui-ref-host (desktop SDL3 window)
make ui-ref-dev        # build/musicos-ui-ref.arm
make ref-test          # two-process smoke; SKIPs without a display
make ref-audit         # A13/A14 + readelf zero-exemption gate
./musicos-ui-ref-host --frames 30 --dump /tmp/frame.bgra   # headless frame capture
```

Scope is deliberately limited to the ADR's four MVP items: cold-start handshake, status bar +
now-playing summary, one paginated library page with tap-to-play (`mf_cmd_queue_set()`), and the real
panel handshakes (`power.screen_off` → `present_panel_off()` + `mf_ack_screen()`, `power.wake` with
`resume=0` → `present_panel_on()`, `power.suspend_resume` → `present_reinit()`, and only after that
succeeds does it open the draw gate and `mf_ack_suspend_resume()`, so mem resume never draws on the
old EGL context). SIGTERM/SIGINT are handled for a clean shutdown (release the touch grab, close the
SDK socket). On the
desktop, mouse click = tap, Space/←/→/↑/↓ = play-pause/prev/next/volume, Esc = quit; on the device the
daemon keeps the hardware keys and this frontend only reads the touch panel.

`make launcher-test` runs the real supervisor with both frontends and switches
`musicos-shell-host` ↔ `musicos-ui-ref-host`, asserting primary-role handover, an unchanged
`queue.epoch`, uninterrupted playback and a working screen ACK after each switch. The fixture tracks
are 2 s long, so the test accepts a naturally advanced track as "still playing".

## WebAssembly experience build

`make wasm` builds the browser target (`player/dist/`, served with COOP/COEP headers) using Emscripten, SDL2 display, OPFS/local directory mounting, `platform/wasm/indev_web.c`, `platform/wasm/out_web.c` (AudioWorklet) and the shared full-UI shell wired to the in-process daemon (`DaemonOptions.inproc` + real `RpcServer`/`rpc_server_open_inproc()`; `daemon/rpc/rpc_unix.c` is excluded from the web link). Build and deployment details live in [`platform/wasm/README.md`](platform/wasm/README.md) (ADR-0059).

## Desktop debug build (Linux/macOS)

`make host` builds `musicos-player-host` (`make host DEVICE=wm1a` builds `musicos-player-host-wm1a`), a single-window SDL3 debug harness combining the shared full-UI shell (`SHELL_UI_SRCS`) with an in-process daemon (`DaemonOptions.inproc` → real `RpcServer` + `rpc_server_open_inproc()`, no AF_UNIX socket). The split host shell `musicos-shell-host` speaks the same SDK protocol over AF_UNIX to `musicosd-host`. See ADR-0015 and ADR-0092.

| Layer | Device | Desktop (`make host`) |
|---|---|---|
| Display | EGL fbdev (`../bootui/present.c`) + GLES2 scenes | `platform/host/present_sdl3.c`: native SDL3 **GLES2 context** (llvmpipe/Mesa on a headless box) with the real `frontends/lvgl/ui/gpu_*.c` scenes; `MUSICOS_HOST_GL=0` falls back to the SDL_Renderer texture path |
| Input | `platform/device/indev.c` (evdev touch + `mtk-kpd` / `icx_key`) | `platform/host/indev_sdl3.c` (mouse + keyboard: Space=play, ←/→=prev/next, ↑/↓=vol, P=power, Esc=quit) |
| Audio | `daemon/audio/out_alsa.c` + CXD3778GF mixer/`ovt.bin` | `daemon/audio/out_sdl.c` (SDL3 audio stream + software volume) |
| Paths | `/contents`, `/contents_ext`, `/opt3/musicOS/data` (`p27` state volume) | `shared/pathcfg.c` + `$MUSICOS_*` environment overrides |

```sh
# Prerequisites: pkg-config sdl3 freetype2 libavformat libavcodec libswresample libavutil sqlite3 libjpeg taglib + libunistring
cd musicOS/player
make host -j8
MUSICOS_MUSIC_ROOT="$HOME/Music" MUSICOS_SCALE=2 ./musicos-player-host
```

Headless verification of the GPU path (Xvfb + Mesa llvmpipe):

```sh
MUSICOS_SHOT=/tmp/frame.bmp MUSICOS_SHOT_FRAME=6 \
  xvfb-run -a ./musicos-player-host --state home --frames 12
# MUSICOS_SHOT_FRAME=N waits for the N-th presented frame; MUSICOS_HOST_GL=0
# forces the old software path.
```

Key environment variables: `MUSICOS_MUSIC_ROOT`, `MUSICOS_MUSIC_SD_ROOT`, `MUSICOS_DB_PATH`, `MUSICOS_SCALE` (`1` or `2`), `MUSICOS_WINDOW_SCALE` (`1`–`4`), `MUSICOS_THEME` (`dark`/`light`), `MUSICOS_FONT`, `MUSICOS_OEM_FONT_DIR`, `MUSICOS_JACK_FILE` / `MUSICOS_JACK_PORTS_FILE`, `MUSICOS_LOG` (`error`/`warn`/`info`/`debug`/`off`), `MUSICOS_SHOT`.

## Run

The shipped rootfs is the split stack (ADR-0098/ADR-0100): `S90musicosd` owns `/usr/bin/musicosd`, `S91musicos-ui` runs `musicos-launcher` → `/usr/bin/musicos-shell`, and `musicos-ctl` is the SDK+wire debug CLI. `S90player`/`S95player-watchdog` remain legacy overlay files but the legacy `musicos-player` binary is no longer built or installed. For temporary device runs or debugging, see `../docs/device-debug.md`.

Inspecting a `--dump` raw BGRA frame on the host:

```sh
magick -size 480x800 -depth 8 bgra:frame.rgba frame.png   # 480x854 for WM1A
```

The dump size follows `MUSICOS_SCALE` (1× = 480×800×4, 2× = 960×1600×4); `--dump` writes exactly `display_fb_size()` bytes.

## Architecture guardrails

Two mechanical checks run in this directory; both are cheap enough for every
commit and both are enforced by the 2026-11-24 review follow-up (`MNT-05`).

```sh
make lint              # scripts/arch-check.py: A1-A15 layer/link/spawn + SDK isolation rules
make audio-policy-test # exhaustive matrix for the pure level solver
make sanitize          # ASan+UBSan over the full host test suite (build-host-asan/)
```

`make sanitize` is the release gate for the 2026-11-26 review; it builds every
host test into `build-host-asan/` and keeps one log per binary in
`build-host-asan/sanitize-logs/`.  `make host SANITIZE=1` builds a sanitized
player for reproducing a report by hand.

- `make lint` re-derives the core/ui boundary from the sources: core files may
  not include LVGL or page headers, `audio/` + `library/` + `core/` files must be
  either in `CORESRCS` or in the script's documented allowlist,
  `build/libmusicos_core.a` must not reference `lv_*`/`ui_*`/`page_*`, every GPU
  scene must be claimed and pair its
  `gl_common_frame_begin()` with an end, hot docs must not contain broken local
  links, no `.c` outside `fsutil.c`/`log.c` may call bare `system()`/`fork()`, no
  non-test `.c` may carry a top-level `extern` (A9), and file sizes are ratcheted
  (A10: 600-line ceiling for new files, `FILE_LINE_CEILINGS` for the split ones).
- `libmusicos_core.a` is compiled from `CORESRCS` **without** the LVGL include path and
  without `-include ui/ui_scale.h`; those units are removed from `APP_OBJS` so the
  archive is the only provider (otherwise the linker silently drops duplicates).
- All GPU scenes now draw through the `ui/gl_common.h` envelope, so the floating
  LVGL layers (volume popup, toasts) and `present_gpu_end()` cannot be forgotten
  by one scene again.  The GLES2 declarations live in `ui/gl_es2.h`, and the
  shader/VBO/ortho/texture boilerplate the five scene files used to copy is in
  `gl_common_link_program()` / `gl_common_create_unit_quad_vbo()` /
  `gl_common_ortho_rect()` / `gl_common_upload_rgba()`.

## Refactor frame regression

Structural refactors must preserve byte-for-byte UI rendering across all deterministic `--dump` states (masking the clock, the sim battery and the documented animated USB DAC meter):

```sh
make host -j8
python3 scripts/dump-regress.py record build/frame-base --fixtures
# ...edit, rebuild...
python3 scripts/dump-regress.py check  build/frame-base --fixtures
# WM1A (480x854): pass --bin ./musicos-player-host-wm1a --height 854
```

`--dump` reads the LVGL software buffer; the GPU scenes are not exercised by it.
`--dump-gpu PATH` renders the same `--state` through the real GLES2 scene
(`display_create(1)`, every hardware-acceleration switch forced on) and reads the
GL surface back (`present_gpu_readback_bgra()`), failing when no GL surface
exists or the expected scene never claims it:

```sh
SDL_VIDEODRIVER=offscreen ./musicos-player-host --dump-gpu build/g.raw --state playlist
python3 scripts/dump-regress.py record --gpu build/gpu-base --fixtures
python3 scripts/dump-regress.py check  --gpu build/gpu-base --fixtures
python3 scripts/dump-regress.py --gpu-smoke --fixtures   # no baseline needed
```

`--gpu` covers the seven states with a GPU scene (`compact`, `expanded`, `mini`,
`playlist`, `library-tracks`, `settings`, `visualizer-fft`) and prefixes its
frames with `gpu-`.  `--gpu-smoke` also asserts each frame is a real GLES2 frame:
it must be much closer to the same state's software `--dump` than to that frame
flipped vertically or with R/B swapped.  `--dump-gpu` needs the offscreen EGL
surface on a headless host (the script sets `SDL_VIDEODRIVER=offscreen`).

The split frontend renders the same matrix (ADR-0100 Phase 3 prerequisite):
`musicos-shell-host` accepts `--state NAME` plus `--dump PATH` / `--dump-gpu
PATH`, and `dump-regress.py --shell` renders every frame through a fresh
`musicosd-host` fixture (67 software frames, then 7 GPU frames in a second
pass).  The fixture database is built inside the run, and the shell's
status-bar clock/battery plus the documented USB-DAC meter remain the only
masked regions.

```sh
make shell-ui daemon-host ctl    # musicos-shell-host + musicosd-host + musicos-ctl
make shell-dump-regress-record   # once: 67 software + 7 GPU frames
make shell-dump-regress          # compare + gpu-smoke
```

The baselines default to `../../.frame-baseline-shell-regress{,-gpu}`; override
`SHELL_REGRESS_BASE` / `SHELL_REGRESS_GPU_BASE` to keep them elsewhere.  Each
state starts its own daemon, so the host sim's wall-clock battery drain and the
daemon's queue/session state cannot leak from one frame into the next.

## Power management

`power.c` is pure platform-independent policy driven by `PowerPlatform` (`power_sysfs.c`) and the daemon loop; the shell power/display hooks live in `app/shell_ui_events.c`; the `PowerConfig` defaults/clamp/parse/load/save serialisation lives in `power_config.c` so `power_test` can exercise it without a platform. Full state-machine rules, CPU lock modes (`perf_mode=0/1/2`), screen-off playback xrun ladder, low-battery cutoffs, and `autosleep=mem` gates are documented in `../docs/power-management.md`.

## Theme / palette

The design language (principles, tokens, shared elements) is described in [docs/ui-design.md](../docs/ui-design.md). All semantic color tokens live in [`frontends/lvgl/ui/ui_theme.h`](frontends/lvgl/ui/ui_theme.h) / [`frontends/lvgl/ui/ui_theme.c`](frontends/lvgl/ui/ui_theme.c) (`C_*` for LVGL, `C_*_RGB` for canvas/GL, `ui_theme_clear_gl()`). Dark (`0`) is warm cream on black; Light (`1`) is ink on warm paper (`#f7f4ee`) with soft grey media placeholders (`C_ART_BG`). Toggling `Settings → Display → Appearance → Light Theme` writes `/opt3/musicOS/data/theme.conf`, saves the session, and restarts cleanly. `Appearance → Accent Color` stores one of the `UiAccent` presets in the same file (`accent=blue`), or the user's own colour (`accent=custom`, `custom=ff8800`), which `ui_theme_readable()` keeps at 4.5:1 against the page; the shell reads it once at startup, before the first widget is created.

## Display path / BGRA

`../bootui/present.c` uploads LVGL's ARGB8888 (little-endian BGRA) buffer via `AUTO` probing (`GL_BGRA_EXT` direct zero-swizzle on Mali-450 MP, shader `.bgra` fallback, `--present-bgra=cpu` diagnostic). Active GPU scenes (`ui/gpu_scene.c` owner registry: `gpu_home`, `gpu_browser`, `gpu_panel`, `visualizer/gpu_draw`) claim the EGL surface via `present_gpu_begin()/end()`, rebuild GL objects when `present_context_gen()` advances after suspend/resume, and hand clean GL state back on close (ADR-0054, ADR-0070). Kernel scanout capture uses `../tools/device/fb_capture.c`.

## Volume table

`/opt3/musicOS/data/dac/ovt.bin` (84942-byte Sony output-volume table + 8-byte sum/xor = 84950 bytes) is required for CXD3778GF hardware `master volume` attenuation; without it the engine falls back to software PCM scaling. It is proprietary device data (never committed to git) and auto-provisioned on first boot by `S17dac` from p19 `/system/usr/share/audio_dac/ov_127x.tbl` into the p27 state root.

## Known limitations

- **Device soak & pending verifications** (tracked in `../docs/TODO.md`): ADR-0091 dual-source mix mode on-device soak (`MIX-01`), Mali `eglTerminate` intermittent hang keeping `auto_suspend=0` by default (`PWR-30`), 2-hour Bluetooth/playback soak (`HW-04h`), DSD native/DoP (`HW-02`/`HW-04d`), and Chinese pinyin collation (`UI-04`).
- **Maintainability & parity items** (ADR-0092, `MNT-01..05`): cold-boot auto-apply of saved `eq/current.conf` and 44.1k/48k EQ family auto-switching (`MNT-02`), mix-mode phone AVRCP fader isolation (`MNT-02`), unified FFmpeg audio suffix table between `library` and `browser` (`MNT-02`), `gpu_home` idle dirty-sleep (`MNT-03`), host SDL3 GLES2 scene parity (`MNT-05`), and `AudioPolicy` / `libsvc.a` boundary enforcement (`MNT-05`).
- **Advanced Settings**: `Settings → About → Advanced` provides live read-only log viewing, volume step calibration, 3-mode performance settings, and 77.5 Hz touch testing.

## Files

> Architecture guardrails and target layering (`libmusicos_core.a` vs UI/App) are defined in ADR-0027 and ADR-0092 (historical split log in `../docs/archive/player-module-split.md`).

| Path | Purpose |
|---|---|
| `shared/` | Shared UI-free & daemon-safe layer: `shared/wire/` (`libmusicos_wire.a`: `json`, `json_scan`, `tap_shm`, `eq_math`, public facade under `shared/wire/include/wire/`), base helpers (`log`, `fsutil`, `pathcfg`, `platform.h`), and cross-layer config/status types (`display_config`, `power.h` + `power_config.c`, `eq_types.h`, `eq_profile`, `btsink_status.h`, `usbdac_status.h`) |
| `daemon/` | Headless daemon `musicosd` & `libmusicos_core.a`: entry (`musicosd_main.c`), player domain & daemon loop (`core/`), NDJSON RPC control plane (`rpc/`, protocol doc [`../docs/frontend-protocol.md`](../docs/frontend-protocol.md)), audio/mix/volume/loudness (`audio/`), FFmpeg/TagLib codec boundary (`media/`), SQLite library (`library/`), power state machine & sysfs (`power/`), storage & UMS (`storage/`), and BlueZ/BT Sink/USB DAC/EQ hardware backends (`bt/`, `btsink/`, `usbdac/`, `eq/`) |
| `sdk/` | Frontend C SDK (`libmusicos_frontend.a` on Host and ARM): public headers under `sdk/include/musicos_frontend/` + implementation under `sdk/src/`. Compiled strictly with `-Isdk/include -Ishared/wire/include` (never `-I.`, LVGL, or `UI_SCALE_FLAGS`); gated by `make mf-test`, `make mf-leak-test`, and A11/A12 |
| `frontends/lvgl/` | Default LVGL 9.6 frontend (`musicos-shell`): entry/events/wiring/dump/restore (`app/`), theme/fonts/widgets/list/GPU scenes (`ui/`), home breakpoints & overlays (`page/`), library/m3u/files browsers (`browser/`), settings stack (`settings/`), full-screen visualizer (`visualizer/`), and `eq/` / `usbdac/` / `btsink/` UIs |
| `frontends/ref/` | Zero-exemption reference frontend (`musicos-ui-ref`): links `libmusicos_frontend.a` + `libmusicos_wire.a` + `present` only (no LVGL, no `frontends/lvgl/`); audited by `make ref-audit` and exercised by `make ref-test` + `launcher-test` |
| `tools/launcher/`, `tools/ctl/` | Standalone system tools: `musicos-launcher` frontend supervisor/hot-switcher and `musicos-ctl` pure SDK+wire debug CLI (`--status` / `--watch` / raw `METHOD` / `--events`) |
| `platform/` | Target-specific adapters & simulation: `device/` (evdev `indev`), `host/` (SDL3/SDL2 presenter & input), `wasm/` (Emscripten/AudioWorklet web build), `sim/` (desktop/WASM virtual hardware backends), and `inproc/` (`shell_inproc` / `inproc_bridge` in-process `RpcServer` transport) |
| `tests/` | All host unit & integration tests (`*_test.c`, `*_test.sh`) and test-only `raw_client` helper |
