# RFC-0004: Generic Audio DSP Providers

- **Status**: Implemented (Phase 1 shipped in `main` via #23; host/ARM build, ASan/UBSan, `webd`/`webui` & NW-WM1A real-device verified; NW-ZX300A check pending)
- **Date**: 2026-12-31
- **Scope**: `player/shared/wire/` (MIT), `player/sdk/` (MIT), `player/daemon/dsp/`, `player/daemon/audio/`, `player/daemon/core/`, `player/daemon/rpc/`, `player/dsp/reverb/` (MIT), `player/frontends/lvgl/`, `webd/` (MIT), `webui/` (MIT), `docs/frontend-protocol.md` (MIT), `br2-external/`

## 1. Context & Motivation

`musicosd` currently provides hardware 5-band parametric EQ (CXD3778GF tone RAM via `core_eq_service`), loudness normalization, stereo balance/mono downmix (`channel_dsp.h`), dual-source mixing (`mix.c`), and UI SFX mixing ([RFC-0001](0001-frontend-sfx-shm.md)). However, it has no generic, vendor-independent mechanism for inserting pluggable software PCM DSP effects into the playback pipeline.

Separating software DSP behind a documented, out-of-process provider protocol serves three purposes:

1. **Open-source extensibility**: Contributors and users can add software audio effects (reverb, crossfeed, upsamplers, room/headphone virtualization, dynamic range processing, etc.) without modifying `musicosd` core or linking new dependencies into the daemon.
2. **Runtime & ABI isolation**: Out-of-process execution isolates faults and allows external providers that rely on static runtimes or custom dynamic loaders to run independently of `musicosd`'s Buildroot C library.
3. **Clean boundary for optional external integrations**: Users who wish to integrate optional, device-local external DSP bridges on supported hardware can do so out of tree without introducing vendor-specific ABIs, proprietary libraries, or licensing entanglement into `musicOS` core or public rootfs builds.

The generic DSP architecture and its open-source reference provider must deliver standalone value and remain fully testable and usable even if no external vendor bridge is ever built or installed.

## 2. Goals & Non-Goals

### Goals
1. **Vendor-independent DSP protocol (MIT)**: Define a clean, versioned control-plane and SHM data-plane protocol in `player/shared/wire/` (MIT) and `docs/dsp-provider-protocol.md` (MIT) with zero exposure of `AudioEngine`, `PlayerCore`, ALSA, FFmpeg, or vendor-specific structures.
2. **Out-of-process fault and privilege isolation**: Run external DSP providers as on-demand child processes supervised by `musicosd` under an unprivileged UID/GID (`musicos-dsp`), communicating over `AF_UNIX` + POSIX SHM (`SCM_RIGHTS`).
3. **Support real-world DSP patterns in v1**: Handle both 1:1 effects and integer upsampling effects (`out_rate = in_rate * ratio`, e.g., `1x`/`2x`/`4x`), flexible or rate-keyed fixed block sizes, multi-effect providers, per-effect live status/bypass, and provider-declared headroom attenuation.
4. **Deterministic real-time audio path**: Keep `writer_thread` free of heap allocation, JSON parsing, disk I/O, and unbounded blocking; enforce bounded deadlines with instant dry-audio (or rate-preserving resampler) fallback on crash, hang, or unsupported format.
5. **Open-source reference provider**: Ship at least one useful, MIT-licensed standalone provider (`musicos-dsp-reverb`) exercising the exact external protocol used by third-party providers.
6. **Declarative, frontend-agnostic configuration**: Expose provider discovery, per-effect runtime status, latency, bypass reasons, and self-describing parameters over `musicosd`'s control-plane RPC, MIT Frontend SDK (`libmusicos_frontend.a`), `musicos-shell`, and `webd`/`webui`—preserving strict A1–A16 layering boundaries.
7. **Add-on trust parity**: Align optional third-party DSP provider installation with [RFC-0003](0003-optional-codec-addons.md) (`/opt3/musicOS/addons/`, ABI metadata guard, no unattended execution from user-writable media storage).

### Non-Goals
- Reimplementing or embedding any proprietary DSP algorithms, symbols, headers, or firmware binaries in `musicOS`.
- Extending [player/LICENSE-EXCEPTION.md](../../player/LICENSE-EXCEPTION.md) (which is strictly scoped to Sony EGL/GLES graphics libraries) to proprietary DSP libraries.
- Building a full plugin host ecosystem (VST3/LV2/CLAP) or arbitrary multi-provider DSP graphs in v1 (single active provider exposing one or more ordered effects in Phase 1).
- Replacing existing hardware 5-band PEQ, hardware DAC volume table (`ovt.bin`), loudness normalization, or `channel_dsp` accessibility mono/balance controls.
- Supporting non-integer/arbitrary resampling ratios, dual-source mix mode, exclusive USB DAC, or exclusive Bluetooth Receiver in Phase 1 (deferred to Phase 3).

## 3. Codebase Grounding & Audio Pipeline Integration

### 3.1 Existing Audio Pipeline & Unified Insertion Point

In `musicosd`, local playback flows through two threads defined in `player/daemon/audio/engine.h`:

1. `decoder_thread` (`decoder.c`) decodes files via FFmpeg into interleaved full-scale `int32_t` (`S32_LE`), resamples to the fixed codec rate on Bluetooth A2DP / AirPlay routes, applies desktop software volume when `!audio_hw_volume_active() && !bt`, and fills `g_eng.fifo` (up to `FIFO_SECONDS = 1` s deep).
2. `writer_thread` (`writer.c`) pulls chunks from `g_eng.fifo`, applies `cal_gain_q20` and `track_gain_q20`, pushes to `push_ring()` (visualizer tap), mixes UI SFX via `audio_sfx_mix_route()`, and writes to `AudioOutputOps::write()` (where `out_alsa.c` / `out_airplay.c` / `out_sdl.c` apply `channel_dsp` mono/balance and convert `S32_LE` to the wire format).

The DSP Host integrates as a **single unified stage in `writer_thread`** directly between gain scaling and visualizer/SFX output, while `g_eng.fifo` continues to buffer decoded PCM at **`src_rate`**:

```text
decoder_thread -> g_eng.fifo (<= 1 s @ src_rate)
  -> writer_thread:
       1. Pull src_rate chunk from FIFO; apply cal_gain_q20 & track_gain_q20
       2. >>> dsp_host_process() <<<   (src_rate -> out_rate = src_rate * rate_ratio;
                                        internal fixed-block accumulation if provider requires it;
                                        skipped if disabled / bypassed / cal_active)
       3. push_ring()                  (MusicosTapShm sees post-DSP music @ out_rate, pre-SFX)
       4. audio_sfx_mix_route()        (UI clicks remain dry @ out_rate, unaffected by music DSP)
       5. ops->write()                 (channel_dsp mono/balance -> wire S16/S24/S32 -> ALSA/AirPlay/SDL)
       6. Hardware DAC (wired only)    (CXD3778GF 5-band PEQ tone RAM + 0..120 hardware volume table)
```

**Why a single `writer_thread` stage (and explicit buffering trade-off)?**
- **Single IPC hop for multi-effect providers**: A provider that chains an upsampling effect and a post-upsample effect runs both in one session round-trip rather than splitting across `decoder_thread` and `writer_thread` with two helper processes.
- **Responsive controls & lower FIFO memory**: Keeping DSP after `g_eng.fifo` keeps same-rate toggle and parameter changes within the ~100 ms ALSA output buffer instead of ~1.1 s (FIFO + ALSA) lag, and keeps `g_eng.fifo` at `src_rate` (4x less RAM than a 176.4 kHz FIFO: ~352 KiB vs. ~1.4 MiB).
- **Clean `writer.c` locking & output invariants**: `dsp_host.c` owns any fixed-block accumulation buffer internally; `writer.c` never drops `g_eng.mu` per chunk for provider control queries. UI clicks ([RFC-0001](0001-frontend-sfx-shm.md)), `channel_dsp` mono/balance, and hardware DAC volume remain downstream of DSP.
- **Reduced buffering margin trade-off (explicit validation requirement)**: In PR #14's prototype, 4x upsampling ran in `decoder_thread` *before* `g_eng.fifo`, giving it up to ~1 s of FIFO cushion to absorb CPU spikes. Moving upsampling into `writer_thread` reduces the available spike-absorption margin to the **~100 ms ALSA output buffer** (`out_alsa.c`). Phase 1 real-device verification must therefore validate this unified `writer_thread` stage under representative heavy workloads modeled after PR #14 (~50–60% single-core load, 512→2048 fixed blocks, concurrent UI scrolling on ZX300A/WM1A); if hardware tests show unacceptable xruns even with SHM zero-copy and `nice -10`, fallback mitigations (such as increasing ALSA buffer margin or adding a decoupled pre-output queue) will be evaluated based on measured data.
- **Bit-depth promotion & rate negotiation on wired output**: At stream open (`audio.c`), `dsp_host_query_output_spec()` performs a lock-free in-memory lookup of the active provider's expected overall `rate_ratio` (`1`, `2`, or `4`) for `(src_rate, channels, route)` without blocking on IPC. On wired `hw:0,0`:
  - `g_eng.rate = g_eng.src_rate * rate_ratio` (bounded to `<= 192000` Hz; stays in the same 44.1k/48k hardware EQ clock family).
  - When any DSP effect is active on wired output, `spec.bits` is promoted to 32-bit (falling back via `pick_format()` in `out_alsa.c` if needed) so 16-bit sources processed in 32-bit DSP keep full dynamic range into the DAC.

### 3.2 Phase 1 Route, Format & Upsampling Matrix

| Path / Route | Phase 1 Behavior | Rationale |
|---|---|---|
| Local exclusive → Wired (`hw:0,0` 3.5 mm / 4.4 mm) | **Supported** (1x and integer upsampling `2x`/`4x` up to 192 kHz) | Primary Walkman listening route (`writer.c` → `out_alsa.c`). |
| Local exclusive → BT A2DP Source (`bluealsa:...`) | **Supported** (same-rate 1x only; subject to effect `supported_routes`) | Fixed negotiated A2DP codec rate in `writer.c`; rate-changing effects report `route_unsupported`. |
| Local exclusive → AirPlay 2 Sender (`airplay:...`) | **Supported** (same-rate 1x @ 44.1 kHz; subject to effect `supported_routes`) | Fixed 44.1 kHz `out_airplay.c` transport; rate-changing effects report `route_unsupported`. |
| Desktop simulator (`out_sdl.c`) | **Supported** (1x and integer upsampling) | Identical `writer.c` loop; enables full host/CI/sanitizer testing without hardware. |
| Calibration tone (`g_eng.cal_active == 1`) | **Always bypassed** (`calibration`) | Volume-step calibration must remain uncolored. |
| Dual-source Mix Mode (`mix.c`, `g_eng.mix_output == 1`) | **Bypassed in Phase 1** (`mix_mode`) | Deferred to Phase 3 until real-device CPU budget with concurrent resampling + mixing + DSP is measured. |
| Exclusive USB DAC (`uac_stream.c`) & BT Receiver (`btsink/backend.c`) | **Bypassed in Phase 1** (`route_unsupported`) | Separate real-time capture/playback threads with tight drift-control and `HZ=100` ALSA jiffies guards; deferred to Phase 3. |
| Emscripten WASM (`MUSICOS_WASM`) | **Stubbed unavailable** | No external child processes in WASM; compiles cleanly with `available = false`. |

**Format, block-size, internal pipeline, and headroom rules**:
- **Provider-owned internal pipeline**: When a provider exposes multiple effects, the **provider** owns internal effect ordering, intermediate formats/buffers, inter-effect headroom staging, and internal block-size coordination. `musicosd` negotiates **only the single overall session input/output contract** (`in_rate`, `out_rate`, `rate_ratio`, `format`, `channels`, `fixed_block_frames`).
- **Wire PCM formats**: `DSP_FMT_S32_LE` (mandatory host baseline, zero conversion from `writer.c`), `DSP_FMT_F32_LE` (host converts `S32_LE ↔ F32_LE` with `NaN`/`±Inf` → `0.0f` sanitization and `[-1.0f, +1.0f]` clamping on return), and `DSP_FMT_S16_LE`.
- **Unsupported format bypass**: If the active stream's sample rate or channel count is not supported by an effect (e.g., an upsampling effect restricted to 44.1/48 kHz while playing a 96 kHz FLAC), that effect enters **`bypassed (unsupported_format)`** while other compatible effects in the same provider remain **`active`**. `musicosd` never silently downsamples hi-res streams to fit a narrower DSP.
- **Fixed block sizes (`block_frames_by_rate`)**: Providers may declare either `flexible` block sizing (`min_block_frames..max_block_frames`) or `fixed` exact block sizes per input sample rate (e.g., `44100/48000 -> 512`, `88200/96000 -> 1024`, `176400/192000 -> 2048`). When `fixed` is negotiated, `dsp_host.c` accumulates input frames in a pre-allocated ring and dispatches exact `fixed_block_frames` blocks to the provider.
- **Headroom attenuation**: Upsampling filters and harmonic/reverb effects can raise inter-sample peaks above 0 dBFS on full-scale masters. Each effect (or the overall session) may declare optional `headroom_db` (e.g. `-2.0..0.0` dB) and whether the provider applies it internally or requests host-side pre-attenuation; the host always enforces final saturation (`INT32_MIN..INT32_MAX`) and tracks `DSP_RSP_FLAG_CLIPPED`.

### 3.3 Frame Accounting, Latency, EOF, Gapless & Fallback Semantics

**Frame coordinate domains**:
- `g_eng.fifo` and `dsp_host`'s internal fixed-block accumulation buffer (`pending_in`) count frames in **`src_rate`**.
- `g_eng.stream_written`, `g_eng.track_start_written`, `g_eng.writer_inflight`, `g_eng.boundary_target`, and `out_delay_frames()` count frames in **`out_rate` (`g_eng.rate = src_rate * rate_ratio`)**, matching `audio_position_seconds()` (`audio.c`).
- `out_delay_frames()` returns `ops->delay_frames() + (long)pending_in * rate_ratio + provider_latency_frames` (all in `out_rate` frames; clamped `>= 0`).

| Event | Host Behavior |
|---|---|
| **Stream open / rate or format change** | `audio.c` queries expected overall `rate_ratio` from in-memory provider capabilities without blocking RPCs and opens the output at `out_rate = src_rate * rate_ratio`. If a matching `DspDataSession` is not yet published (e.g., provider still warming up), `writer_thread` immediately plays dry audio (using `libswresample` if `rate_ratio > 1`) and attaches the session once ready. |
| **Same-spec gapless track switch** (`decoder.c`) | `decoder_next_track()` compares `nd->rate == g_eng.src_rate && nd->channels == g_eng.src_channels && nd->bits == g_eng.src_bits` (source-to-source, **not** `nd->rate == g_eng.rate`) so gapless playback continues under `2x`/`4x` upsampling. `boundary_target` is computed in `out_rate` frames as `stream_written + writer_inflight + (fifo_count + pending_in) * rate_ratio`. Partial fixed-block frames carry across same-spec boundaries without zero-padding or state reset. |
| **Mid-stream fault & fallback (continuous & safe > seamless)** | Any data-plane watchdog timeout, `POLLHUP`, provider error, or frozen-spec protocol violation **immediately invalidates the active `DspDataSession`** (its SHM mapping is retired and never reused). `writer_thread` immediately drains any uncommitted `pending_in` and processes subsequent FIFO frames via dry passthrough (`rate_ratio == 1`) or a lazily initialized `libswresample` plain upsampler (`src_rate -> out_rate` when `rate_ratio > 1`) until the stream ends or reopens. **Policy**: Continuous, pitch-accurate, safe playback takes priority over seamless fault recovery—a brief transient, headroom level step, or minor sample-count/tail discrepancy across a fault boundary is explicitly acceptable. |
| **Toggle / parameter change during playback** | Changes that preserve the frozen session spec (`out_rate`, `format`, `channels`, `fixed_block_frames` unchanged) apply live via `dsp.set_config` (with a 10 ms wet/dry crossfade on enable/disable). Changes that alter the session spec (reported by the provider via `needs_reopen: true` without mutating the running session) cause `musicosd` to close the session, reopen the track at its audible position (`audio_start_at` / `audio_start_at_paused`), re-arm next-track prefetch (`core_queue_arm_engine()`), and open a fresh session—preserving paused state if paused. |
| **Seek / pause-drop (`pause_dropped = 1`) / stop / handover** | Clears `pending_in` (and resets any fallback `SwrContext`) and sets atomic `need_reset`, attaching `DSP_BLOCK_FLAG_RESET` to the next `DspBlockReq` (zero control-plane blocking). On `stop` / `audio_mix_enter()`, the active data session detaches well within `handover_wait_writer()`'s 500 ms budget. |
| **True EOF (`drain == 1`)** | When `decode_done && fifo_count == 0`, if `pending_in > 0`, `dsp_host` zero-pads to `fixed_block_frames`, runs one final block, and emits exact `pending_in * rate_ratio` frames (trimming the padded tail to preserve exact track duration). When `supports_drain == true` and `provider_latency_frames > 0` (and not stopping/seeking), it may additionally feed up to `min(provider_latency_frames, out_rate / 10)` (capped at 100 ms) zero frames with `DSP_BLOCK_FLAG_DRAIN`. |
| **Mem suspend / shutdown** (`daemon_power.c`) | `ph_prepare_suspend()` and `ph_prepare_shutdown()` call `dsp_supervisor_suspend()` / `dsp_supervisor_shutdown()` to cleanly close sessions and terminate the child provider before freeze/power-off, mirroring `airplay_backend_suspend()` and `web_backend_suspend()`. |

## 4. Threading & Supervision Architecture

`musicosd` owns DSP lifecycle through three strictly separated execution contexts:

1. **Daemon main loop (`daemon_poll.c` / `rpc_dsp.c`)**:
   - Handles all `dsp.*` RPC calls within the ≤ 25 ms control-loop budget (`docs/frontend-protocol.md` §9); **never** waits synchronously for child startup or control sockets.
   - Persists user configuration atomically to `<music_config_dir()>/dsp.json` (with 1 s drag debounce for slider updates, matching `audio_settings.c`).
   - Enqueues asynchronous commands (`ENABLE`, `DISABLE`, `SELECT`, `SET_CONFIG`, `STREAM_SPEC`, `SUSPEND`) to the supervisor thread and emits `dsp.changed` on state changes.
2. **DSP Supervisor thread (`player/daemon/dsp/dsp_supervisor.c`)**:
   - Mirrors `player/daemon/airplay/backend.c`: exclusively owns provider discovery, asynchronous pre-warming at `daemon_start()` when `enabled == 1`, child spawning via `proc_spawn_as()`, control-plane NDJSON RPC (`START_MS = 4000` ms cold-start budget for heavy external libraries), `SCM_RIGHTS` session handoff, child reaping (`waitpid(..., WNOHANG)`), and crash backoff.
   - Publishes an active `DspDataSession` handle (`shm_ptr`, `data_fd`, `session_id`, `format`, `in_rate`, `out_rate`, `rate_ratio`, `fixed_block_frames`, `channels`) to `writer_thread` under a narrow real-time mutex (`dsp_rt_mu`) that is **never** held across control-plane I/O or `waitpid()`.
   - **Locking invariant**: `dsp_supervisor` never acquires `g_eng.mu`; `writer_thread` never waits on `dsp_supervisor`.
3. **Audio `writer_thread` (`player/daemon/audio/writer.c` → `dsp_host.c`)**:
   - Calls `dsp_host_process()` per chunk with zero heap allocations, zero JSON parsing, and zero disk I/O.
   - Holds `dsp_rt_mu` only around the bounded data-plane exchange.

### Why On-Demand Supervision + Async Pre-Warming?
Providers are launched by `musicosd` via `proc_spawn_as()` rather than run permanently by `/etc/init.d/`:
- **Zero idle overhead when disabled**: When DSP is off (default), no provider process runs and zero RAM or wakeups are consumed.
- **No track-start stall when enabled**: When `enabled == 1` in `dsp.json`, `daemon_start()` triggers asynchronous pre-warming on `dsp_supervisor` so heavy external libraries (~1 s cold load on Cortex-A7) are already ready before playback begins, without blocking RPCs.
- **Real-time priority with privilege drop**: Because `out_alsa.c` uses a 100 ms output buffer and an unprivileged process lacks `CAP_SYS_NICE`, `musicosd` sets `nice = -10` in the child **before** dropping privileges to `musicos-dsp` (UID/GID 3021).
- **Clean crash & timeout containment**: On any data-plane watchdog timeout or protocol error, `writer_thread` immediately invalidates the active `DspDataSession` (closing `data_fd`, unmapping SHM without reusing it, and waking `dsp_supervisor`). `dsp_supervisor` kills/reaps the wedged child, applies exponential restart backoff (1 s → 3 s → 10 s; >3 session faults in 30 s latches `state = "error"` until user action; sustained healthy processing resets the counter), and creates a **fresh SHM object, `socketpair`, and `session_id`** for any recovery.

## 5. Generic DSP Provider Protocol (MIT)

The wire specification will live in `docs/dsp-provider-protocol.md` (MIT), backed by pure ISO C99 shared wire headers in `player/shared/wire/include/wire/dsp_proto.h` and `player/shared/wire/include/wire/dsp_shm.h` (compiled into `libmusicos_wire.a`, MIT, zero daemon or UI dependencies).

### 5.1 Transport & Linux 3.10.26 Compatibility

Existing `MusicosTapShm` (read-only broadcast S16 visualizer) and `MusicosSfxShm` (fixed 48 kHz S16 fire-and-forget ring) are intentionally **not** overloaded because DSP requires synchronous full-scale block round-trips with deterministic completion, upsampling, and error semantics. Instead, DSP introduces a dedicated, vendor-neutral two-plane transport designed specifically for stock Linux `3.10.26` on MT8590:

- **No `memfd_create(2)`**: Linux 3.10.26 predates `memfd_create` (Linux 3.17). The host creates POSIX shared memory via `shm_open()` (`O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC`, mode `0600`), calls `ftruncate()`, **immediately calls `shm_unlink()`**, and transfers the live fd via `SCM_RIGHTS` over the control socket. This works natively on Linux 3.10.26, leaves zero stale `/dev/shm` files on `SIGKILL`, and works across UIDs without world-writable `/dev/shm` modes.
- **No process-shared mutexes in SHM**: A crashed or buggy provider cannot leave a locked futex or corrupt host synchronization state.
- **Control plane**: `AF_UNIX` `SOCK_STREAM`, UTF-8 NDJSON lines (max 64 KiB). The host binds `/run/musicos/dsp/<pid>-<seq>.sock` (owned by `musicos-dsp`, mode `0600` on device), spawns the provider with `--ctrl-sock <path>` (preserving `proc_spawn_as()`'s close-all-fds-≥3 hygiene), waits via `poll()` (≤ 4000 ms) for `accept()`, and verifies `SO_PEERCRED` (`cred.pid == child_pid`).
- **Data plane**: Unlinked POSIX SHM (`MusicosDspShm`, ~65 KiB) paired with a `socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC)` doorbell whose peer fd is passed alongside `shm_fd` via `SCM_RIGHTS` during `dsp.session_open`.

**Why a `SOCK_SEQPACKET` doorbell instead of `eventfd`?**
1. **Immediate crash detection**: If the provider crashes (`SIGSEGV`/`SIGKILL`), the kernel immediately delivers `POLLHUP`/`EOF` on the doorbell socket, letting `writer_thread` switch to dry/resampler fallback in < 0.1 ms instead of waiting out the deadline.
2. **Lock-step framing without queue buildup**: Strictly one 24-byte `DspBlockReq` / `DspBlockRsp` is in flight per block, so socket send buffers never saturate (avoiding the Linux 3.10 `POLLOUT` EAGAIN quirk observed in `out_airplay.c`) and sequence/session-ID verification rejects any stale reply.

### 5.2 Shared Memory & Doorbell Layout (`wire/dsp_shm.h`, MIT)

```c
#define MUSICOS_DSP_SHM_MAGIC    0x4D445350u /* "MDSP" */
#define MUSICOS_DSP_SHM_VERSION  1u
#define MUSICOS_DSP_MAX_FRAMES   4096u       /* covers 2048 @ 192 kHz & 512x4 = 2048 upsampling */
#define MUSICOS_DSP_MAX_CHANNELS 2u
#define MUSICOS_DSP_BUF_BYTES    (MUSICOS_DSP_MAX_FRAMES * MUSICOS_DSP_MAX_CHANNELS * 4u) /* 32 KiB */

typedef enum {
    DSP_FMT_S32_LE = 1, /* interleaved full-scale int32_t (mandatory baseline) */
    DSP_FMT_F32_LE = 2, /* interleaved IEEE-754 float32 in [-1.0, +1.0] */
    DSP_FMT_S16_LE = 3  /* interleaved int16_t */
} DspPcmFormat;

typedef struct {
    uint32_t magic;       /* MUSICOS_DSP_SHM_MAGIC */
    uint32_t version;     /* MUSICOS_DSP_SHM_VERSION */
    uint32_t session_id;  /* matches dsp.session_open */
    uint32_t format;      /* DspPcmFormat */
    uint32_t in_rate;     /* input sample rate (Hz) */
    uint32_t out_rate;    /* output sample rate (Hz), in_rate * rate_ratio */
    uint32_t channels;    /* 2 */
    uint32_t max_frames;  /* <= MUSICOS_DSP_MAX_FRAMES (per direction) */
    uint32_t in_offset;   /* byte offset to input PCM buffer (64-byte aligned) */
    uint32_t out_offset;  /* byte offset to output PCM buffer (64-byte aligned) */
    uint32_t reserved[6];
    /* Followed by in_pcm[MUSICOS_DSP_BUF_BYTES] and out_pcm[MUSICOS_DSP_BUF_BYTES] */
} MusicosDspShmHeader;

#define DSP_BLOCK_FLAG_RESET   (1u << 0) /* flush internal filter/delay state before processing */
#define DSP_BLOCK_FLAG_DRAIN   (1u << 1) /* zero-padded EOF tail drain */
#define DSP_BLOCK_FLAG_BYPASS  (1u << 2) /* pass input cleanly while keeping state warm */

#define DSP_RSP_FLAG_BYPASSED  (1u << 0) /* provider passed audio unmodified */
#define DSP_RSP_FLAG_CLIPPED   (1u << 1) /* provider clamped output peaks */

typedef struct {
    uint32_t session_id;
    uint32_t seq;
    uint32_t frames;      /* 1..max_frames (exact fixed_block_frames when fixed mode) */
    uint32_t flags;
    uint64_t param_gen;   /* latest committed control-plane config generation */
} DspBlockReq;

typedef struct {
    uint32_t session_id;
    uint32_t seq;
    uint32_t out_frames;     /* in_frames * rate_ratio (<= max_frames) */
    uint32_t latency_frames; /* current algorithmic delay in out_rate frames */
    int32_t  status;         /* 0 = OK, <0 = provider error (host falls back) */
    uint32_t flags;
} DspBlockRsp;
```

**Separate `in_pcm` and `out_pcm` buffers & strict non-reuse on timeout**: Keeping input and output disjoint (~65 KiB total) handles both `1:1` and `2x`/`4x` upsampling without overwriting input frames and prevents partial-write corruption of the dry buffer. **Session invalidation rule**: if a `DspBlockReq` times out at the watchdog cutoff, the provider may still be reading `in_pcm` or writing `out_pcm` asynchronously; therefore the host **must immediately invalidate that `DspDataSession`**, close its `data_fd`, unmap/retire its SHM mapping without writing another block to it, and use a freshly allocated SHM + `socketpair` + `session_id` on any subsequent recovery. For `DSP_FMT_F32_LE`, the host sanitizes `NaN`/`±Inf` → `0.0f` and clamps to `[-1.0f, +1.0f]` before converting back to `int32_t`.

### 5.3 Control-Plane Messages (Host ↔ Provider)

All control messages are synchronous request/response NDJSON objects carrying an integer `id` (sent exclusively by the supervisor thread). **Session-contract immutability**: once `dsp.session_open` succeeds, the negotiated overall input/output specification `(format, in_rate, out_rate, rate_ratio, channels, fixed_block_frames, max_frames)` is **frozen for the lifetime of `session_id`**. Providers must never silently change the output rate, format, channel count, or block size on a live session, and the provider owns all internal effect ordering, intermediate formats, and internal block-size coordination behind that single session contract.

| Method | Direction | Purpose & Key Fields |
|---|---|---|
| `dsp.hello` | Host → Provider | Negotiate `protocol_version: 1`. Provider returns `provider_id`, `name`, `version`, `vendor?`, overall `capabilities` (`formats`, `sample_rates`, `channels`, `block_mode`: `"flexible"\|"fixed"`, `min_block_frames`, `max_block_frames`, `preferred_block_frames`, `block_frames_by_rate?`, `supports_drain`, `realtime_safe_params`), and `effects[]` (max 8 effects, max 16 params/effect). |
| `dsp.session_open` | Host → Provider (+ `SCM_RIGHTS`: `[shm_fd, data_fd]`) | Negotiate and freeze one overall session contract for `{session_id, format, in_rate, expected_out_rate, channels, route, max_block_frames, shm_bytes, effects: [...]}`. Provider maps SHM and replies `{ok, out_rate, rate_ratio, out_format, out_channels, fixed_block_frames, latency_frames, headroom_db, effect_states: [...]}`. Host rejects/closes if `out_rate`/`out_format`/`out_channels` violate v1 bounds or disagree with the open output stream. |
| `dsp.set_config` | Host → Provider | Push effect enable flags and parameter values `{param_gen, effects: [...]}`. Provider validates and applies only updates compatible with the frozen session contract, replying with effective values, `latency_frames`, `headroom_db`, per-effect `effect_states[]`, and `needs_reopen: bool` (plus optional `next_out_rate` / `next_fixed_block_frames` when a spec change requires the host to close this session and reopen a new one—**never** mutating the live session's output spec). |
| `dsp.session_reset` | Host → Provider | Explicit state reset outside active audio blocks. |
| `dsp.session_close` | Host → Provider | Unmap SHM and close `data_fd`. |
| `dsp.ping` / `dsp.shutdown` | Host → Provider | Liveness probe and graceful process exit. |

Any `DspBlockRsp` violating the frozen contract (`session_id` or `seq` mismatch, `out_frames != req.frames * rate_ratio`, or `out_frames > max_frames`) is treated as a fatal protocol violation that immediately invalidates the session.

**Self-describing effect & parameter schema**:
- Per-effect metadata in `effects[]`: `id`, `title`, `description?`, `group?`, `default_enabled`, `supported_sample_rates?`, `supported_routes?` (default `["wired","bt","airplay"]`), `changes_output_rate?` (`bool`), `rate_ratios?` (e.g., `{"44100": 4, "48000": 4}` for lock-free pre-open lookup), `headroom_db?` (`float`, `-12.0..0.0`), `host_apply_headroom?` (`bool`).
- Per-parameter descriptor in `effects[].params[]` (extending [RFC-0002](0002-frontend-custom-settings.md) with continuous `float` parameters):
  - `key` (`^[a-zA-Z0-9][a-zA-Z0-9._-]{0,47}$`), `title`, optional `unit` (e.g., `"%"`, `"ms"`, `"dB"`), optional `group`
  - `type`: `"bool"` | `"int"` | `"float"` | `"enum"`
  - Constraints: `default`, `min`/`max`/`step` (`int`/`float`), `values`/`labels` (up to 8 entries for `enum`).

## 6. Control-Plane RPC, Persistence & Frontend SDK

DSP configuration is exposed as a dedicated domain in `musicosd` (analogous to `eq.*` and `airplay.*`), rather than overloading static `settings.schema` or UI-only `frontend.prefs_*`.

### 6.1 `docs/frontend-protocol.md` Additions (A15 Parity)

| Method | Kind | Roles | Description |
|---|---|---|---|
| `dsp.get` | R | All (incl. `webd`) | Full DSP snapshot: `available`, `enabled` (master switch; preserves per-effect choices when off), `selected_provider`, `active_provider`, `state` (`off`/`starting`/`idle`/`active`/`bypassed`/`error`), `bypass_reason`, `latency_frames`, `latency_ms`, `in_rate`, `out_rate`, `stream_channels`, `headroom_db`, `error`, and `providers[]` with full effect/parameter schemas, current values, and per-effect `effective_state` + `bypass_reason`. |
| `dsp.set_enabled` | W | `primary`, `controller`, `webd` | Toggle master DSP enable (`enabled: 0\|1`); persists preference and starts/bypasses active provider (reopening stream only if `out_rate` changes). |
| `dsp.select` | W | `primary`, `controller`, `webd` | Select active provider (`provider_id`); preserves per-provider saved parameters across switches. |
| `dsp.set_effect` | W | `primary`, `controller`, `webd` | Update one effect's `enabled` flag and/or `params` map for `provider_id`/`effect_id`; validates against declared schema (`BAD_PARAMS` on unknown key or out-of-range value). |
| `dsp.reset` | W | `primary`, `controller`, `webd` | Reset one effect or an entire provider back to declared defaults. |
| `dsp.addon_decide` *(Phase 2/3)* | W | **`primary`, `controller` only** | Confirm or cancel/delete a pending drop-in DSP add-on archive (mirrors `bt.addon_decide`; explicitly denied to `webd` and `observer`). |

- **Event**: `dsp.changed` (broadcast whenever enabled state, active provider, per-effect effective state, bypass reason, output rate, error, latency, or parameters change).
- **Snapshot capability**: `core_write_snapshot()` (`snapshot.c`) adds `"dsp"` to `capabilities[]`.
- **Policy wiring**: All `W` methods require `op_id` + `session_generation` (`rpc_ack.c`), count as user activity (`rpc.c`), and `dsp.get`/`dsp.set_enabled`/`dsp.select`/`dsp.set_effect`/`dsp.reset` are added to `rpc_method_allowed_for_webd()`.

### 6.2 Persistence (`<music_config_dir()>/dsp.json`)

Persisted atomically via `fsutil_write_atomic()` with a 1 s drag debounce (matching `audio_settings.c`):
- Stores **user intent** (`enabled`, `selected_provider`, `providers.<id>.effects.<eid>.{enabled, params}`), bounded to ≤ 32 KiB.
- Keeps **effective runtime state** (`active_provider`, `state`, `bypass_reason`, per-effect `effective_state`, `in_rate`/`out_rate`, `latency_frames`, `error`) strictly in memory, so temporarily unavailable providers, unsupported formats, or route changes bypass cleanly without erasing saved user parameters.

### 6.3 MIT Frontend SDK (`player/sdk/include/musicos_frontend/mf_dsp.h`)

Add pure ISO C99 public header `mf_dsp.h` (included by `mf.h`, passing A11/A12 strict checks with zero `JsonVal` exposure and `mf_`-prefixed symbols only):
- Bounded structs (`MF_DSP_MAX_PROVIDERS = 8`, `MF_DSP_MAX_EFFECTS = 8`, `MF_DSP_MAX_PARAMS = 16`, `MF_DSP_MAX_ENUM = 8`): `MfDspParamType`, `MfDspParamDesc`, `MfDspEffectState`, `MfDspEffectView` (including per-effect `effective_state` and `bypass_reason`), `MfDspProviderView`, `MfDspView`.
- Add `MF_EXT_DSP` to `MfExtDomain` in `mf_events.h` so frontends receive updates through the standard `MF_EV_EXT_STATUS` / `mf_dsp_view()` pattern.
- Commands: `mf_dsp_refresh()`, `mf_cmd_dsp_set_enabled()`, `mf_cmd_dsp_select()`, `mf_cmd_dsp_set_effect()`, `mf_cmd_dsp_reset()`.

### 6.4 Frontend & Web UI Integration
- **`musicos-shell` (LVGL)**: Generic data-driven **Sound Effects / DSP** settings page rendering master switch (preserving effect selections when off), provider selector, live output-rate/latency badge, per-effect switch + status subtitle (`On, processing` / `Not used for this file` / `Headphone jacks only` / `Unavailable`), and auto-generated controls (`bool` toggle, `int`/`float` slider with unit, `enum` selector) using bilingual `player/shared/i18n/str_audio.h` chrome strings.
- **`webd` & `webui`**: `GET /api/v1/dsp` and `PATCH /api/v1/dsp` in `webd`; dynamic DSP card in `webui` Settings with lockstep `en.ts`/`zh.ts` i18n strings.

## 7. Open-Source Reference Provider (`musicos-dsp-reverb`, MIT)

Phase 1 ships a standalone, MIT-licensed open-source reference provider under `player/dsp/reverb/`:
- **Execution model**: Runs exclusively as an **external binary** (`/usr/bin/musicos-dsp-reverb` on device, `./musicos-dsp-reverb-host` on desktop) over the production DSP Provider Protocol. No separate in-process plugin loader is added to `musicosd` in Phase 1, ensuring the IPC/SHM path is exercised end-to-end by default.
- **Core math separation**: Pure C99 Freeverb-style stereo Schroeder/Moorer reverb (`reverb_core.h`/`reverb_core.c`: 8 parallel comb filters + 4 series allpass filters per channel, zero external deps, fixed buffers, zero per-block heap allocation, supporting 44.1 / 48 / 88.2 / 96 / 176.4 / 192 kHz stereo `S32_LE` and `F32_LE`). A standalone `dsp-bench` utility links `reverb_core.c` directly so hardware tests can measure pure-algorithm CPU cost vs. external-process IPC overhead.
- **Parameters** (exercising every schema control type):
  - `preset` (`enum`: `"room"`, `"hall"`, `"studio"`, `"custom"`)
  - `room_size` (`float`, `0.00..1.00`, step `0.05`)
  - `damping` (`float`, `0.00..1.00`, step `0.05`)
  - `wet_pct` (`int`, `0..100`, unit `"%"`)
  - `pre_delay_ms` (`int`, `0..80`, unit `"ms"`)
  - `freeze` (`bool`)

## 8. Trust Model, Discovery & Add-on Packaging

External DSP providers execute native code and follow the same trust boundaries established in [RFC-0003](0003-optional-codec-addons.md):

1. **Built-in providers (read-only rootfs)**: Manifests in `/etc/musicos/dsp.d/*.json` pointing to regular executables under `/usr/bin/`.
2. **Optional local add-on providers (OTA-persistent)**: Installed under `/opt3/musicOS/addons/dsp/<provider-id>/` (automatically accounted under `addons` in `system.opt_usage` and cleared by `system.opt_reset` in `opt_state.c`):
   ```text
   /opt3/musicOS/addons/dsp/<provider-id>/
   ├── manifest.env      # ADDON_SCHEMA=1, ADDON_KIND=dsp, PROVIDER_ID=<id>, ABI_MODE=buildroot|standalone, [BUILDROOT_VERSION=<ver>]
   ├── provider.json     # display metadata + relative exec path ("bin/<exec>")
   ├── bin/<exec>        # regular executable (ELF binary or POSIX wrapper script; non-symlink)
   └── lib/*.so*         # optional provider-private shared libraries
   ```
3. **ABI modes & runtime decoupling**:
   - `ABI_MODE=buildroot` (default): for providers dynamically linked against Buildroot `/usr/lib`; requires `BUILDROOT_VERSION` in `manifest.env` to match `/etc/musicos-release` so OTA glibc upgrades cleanly reject stale binaries instead of crash-looping.
   - `ABI_MODE=standalone`: for self-contained providers (e.g., static musl binaries or add-on bridges that invoke their own runtime loader via an executable wrapper in `bin/`) that depend only on the stable Linux kernel ABI and the MIT DSP Provider Protocol. These survive Buildroot OTA upgrades without rebuild and keep all runtime-specific loader logic strictly inside the add-on rather than `musicosd`.
4. **Validation before launch**:
   - Validate `provider_id` against `^[a-z0-9][a-z0-9_-]{0,31}$`.
   - Parse `manifest.env` as inert key-value text (`fsutil_split_kv()`, never shell execution); require `ADDON_SCHEMA=1`, `ADDON_KIND=dsp`, and valid `ABI_MODE`.
   - Enforce `fsutil_path_within()` + `lstat()` on `bin/<exec>` and all symlink targets inside the addon tree; reject world-writable files, `..` traversal, or symlink escapes.
5. **No unattended execution from media storage**: `musicosd` never discovers or executes binaries from `/contents/` or `/contents_ext/`. Optional drop-in archives (`/contents/musicOS/addons/dsp-<id>.tar.gz` / `.remove`) are detected via `lstat()` only and require explicit on-device confirmation (`dsp.addon_decide`, `primary`/`controller` only) with archive size cap (≤ 8 MiB), entry-type/path validation, and atomic swap.
6. **Privilege isolation & scheduling priority**: Add `musicos-dsp` (UID 3021, GID 3021, `/bin/false`, zero supplementary groups) to `br2-external/board/musicos/users-table.txt`. `musicosd` spawns providers via `proc_spawn_as()`, setting `nice = -10` **before** dropping privileges to `musicos-dsp` (since UID 3021 cannot lower its own nice value) along with sanitized `PATH`/`LD_LIBRARY_PATH` and `RLIMIT_NOFILE`. Without GID 3003 (`inet`), GID 3010 (`musicos-media`), or GID 3011 (`musicos-rpc`), providers have no network access (enforced by Sony 3.10's `CONFIG_ANDROID_PARANOID_NETWORK=y`), no media-partition write access, no `core.sock` access, and no ALSA device access.

## 9. Licensing & Out-of-Tree Integration Boundaries

| Component | License | Notes |
|---|---|---|
| `player/daemon/dsp/`, `player/daemon/audio/`, `player/daemon/rpc/`, `player/frontends/lvgl/` | **GPL-3.0-or-later** | Existing musicOS core/frontend license. |
| `docs/dsp-provider-protocol.md`, `player/shared/wire/include/wire/dsp_*.h`, `player/shared/wire/dsp_*.c` | **MIT** | Vendor-neutral wire protocol and SHM helpers. |
| `player/sdk/include/musicos_frontend/mf_dsp.h`, `player/sdk/src/mf_dsp.c` | **MIT** | Pure ISO C99 Frontend SDK extension. |
| `player/dsp/reverb/` (`musicos-dsp-reverb`) | **MIT** | Open-source reference provider and third-party template. |
| `webd/`, `webui/` DSP endpoints & UI | **MIT** | Existing web stack license. |

- **No proprietary assets in public builds**: Public `br2-external/configs/musicos_defconfig`, source repositories, CI artifacts, and GitHub Releases contain only open-source components (`musicos-dsp-reverb`) and zero proprietary binaries, headers, or vendor ABI definitions.
- **No extension of EGL exception**: [player/LICENSE-EXCEPTION.md](../../player/LICENSE-EXCEPTION.md) applies exclusively to Sony EGL/GLES graphics libraries and is not extended to DSP libraries.
- **Optional external vendor bridges**: Any future vendor-specific bridge (such as an independently authored, MIT-licensed `musicOS-for-walkman/sony-dsp-bridge` repository adapting libraries already present on a user's device) must live strictly outside `musicOS`, communicate exclusively through the generic MIT DSP Provider Protocol, and remain completely optional. A separate repository, MIT license, or process boundary does not by itself establish legal compliance; technical coupling, source provenance, original license terms, and distribution practices must be reviewed independently before publishing any vendor bridge.

## 10. Performance Budgets & Verification Plan

### 10.1 Real-Time Processing Budget vs. Hard Watchdog Timeout (MT8590, Linux 3.10.26)

Target budgets are acceptance gates to be measured and reported separately for **NW-ZX300A** and **NW-WM1A** before marking Phase 1 complete. **Normal real-time processing budgets** (steady-state block times required to avoid ALSA xruns) are strictly distinct from the **hard watchdog timeout** (a last-resort hang cutoff that immediately invalidates the session):

| Metric | Category | Target / Contract |
|---|---|---|
| Null/passthrough external provider IPC round-trip (10 ms chunk) | Normal RT budget | Median ≤ 0.5 ms, p99 ≤ 2.0 ms (44.1–96 kHz); p99 ≤ 3.0 ms (192 kHz) |
| `musicos-dsp-reverb` total per-block time (IPC + compute) | Normal RT budget | ≤ 3.0 ms avg @ 44.1/48 kHz; ≤ 5.0 ms avg @ 96 kHz |
| Representative PR #14-class heavy workload (multi-effect + 4x upsampling, 512→2048 fixed blocks) | Normal RT budget | Sustained avg well below one block period (~11.6 ms @ 44.1 kHz, e.g., ≤ 6–7 ms / ~50–60% of 1 core), validated inside `writer_thread`'s 100 ms ALSA ring with `nice -10` + SHM zero-copy |
| Hard data-plane watchdog (`DSP_BLOCK_WATCHDOG_MS`) | Watchdog cutoff (not normal budget) | **50 ms** (half of 100 ms ALSA ring, 1/10 of 500 ms handover gate); **a single watchdog trip immediately invalidates the session and retires its SHM**, switching to fallback until `dsp_supervisor` recovers in a fresh session |
| Cold-start handshake budget (`START_MS`) | Control-plane startup | 4000 ms (asynchronous on `dsp_supervisor`; never blocks RPC loop) |
| Control-change audible latency (same-rate, wired ALSA 100 ms buffer) | Responsiveness | ≤ 120 ms |
| Active session memory footprint | Resource budget | ~65 KiB SHM (unlinked); ≤ 2 MiB RSS for `musicos-dsp-reverb`; 0 B when disabled |
| Playback stability | Soak gate | 0 ALSA xruns over 10-minute playback + UI scroll soak (including heavy workload stress test) |

### 10.2 Verification Gates

1. **Unit & Sanitizer tests (`SANITIZE=1`, host CI, zero Walkman hardware required)**:
   - `dsp-proto-test`: `MusicosDspShm` creation/unlinking/`SCM_RIGHTS` handoff, `SOCK_SEQPACKET` doorbell sequence/session verification, frozen-spec violation rejection (`out_frames != req.frames * rate_ratio`), `S32_LE`/`F32_LE`/`S16_LE` conversion, `NaN`/`Inf` sanitization, fixed-block accumulation + EOF trim, and descriptor validation.
   - `dsp-host-test`: end-to-end `musicosd` ↔ `musicos-dsp-reverb-host` plus a mock test provider (supporting `1x` & `4x` upsampling, fixed blocks, multi-effect coordination, and fault injection) covering:
     - `SIGKILL` crash → `POLLHUP` immediate session invalidation + dry fallback (`1x`) / `libswresample` plain-upsample fallback (`4x`);
     - single hang → 50 ms watchdog immediately invalidates the session (verifying zero writes to the retired SHM), kills/reaps the hung process, and recovers only via a fresh `session_id` + SHM;
     - frozen-spec enforcement (`dsp.set_config` returning `needs_reopen: true` triggers clean close + stream reopen + fresh session; unexpected `out_frames` in `DspBlockRsp` invalidates the session);
     - cold-start non-blocking playback startup;
     - exact output frame count (`src_frames * rate_ratio`) across non-block-aligned track lengths and same-spec gapless track transitions (including `pending_in` boundary and latency accounting);
     - unsupported format per-effect bypass (e.g., 96 kHz track bypassing a 44.1/48 kHz-only effect while keeping a 96 kHz-capable effect active);
     - seek/pause/stop reset flags, rate-changing reopen preserving paused state and audible position, wet/dry crossfade, and `dsp.json` persistence across restart.
   - `mf-test` / `rpc-test`: `dsp.*` RPC commit points, `webd` allowlist enforcement, and MIT SDK `mf_dsp_*` view/events.
2. **Architecture, i18n & audit gates**:
   - `make -C player lint` (A1–A16: `CORESRCS` classification, A7 `proc_spawn_as`, A10 ≤ 600 lines per new C file, A11/A12 C99 MIT SDK purity, A13/A14 zero daemon leakage, A15 `docs/frontend-protocol.md` parity, A6 doc links).
   - `python3 scripts/i18n-check.py --strict-cjk`, `make -C player shell-audit classic-audit`, `cargo test` in `webd/`, and clean Buildroot build with zero external add-ons installed.
3. **Real-device verification (reported separately for NW-ZX300A and NW-WM1A)**:
   - Measure `dsp-bench` (direct `reverb_core` vs. external IPC) across 44.1 / 48 / 96 / 192 kHz.
   - Stress-test the unified `writer_thread` stage with a **representative PR #14-class heavy workload** (synthetic open-source load provider matching ~50–60% single-core CPU with 512→2048 fixed-block 4x upsampling) alongside active UI scrolling/library browsing to confirm zero ALSA xruns within the 100 ms ALSA buffer margin.
   - Verify wired 3.5 mm / 4.4 mm, Bluetooth A2DP source, and AirPlay 2 playback with live enable/disable and parameter dragging (no clicks, pops, or xruns).
   - Verify route switches (wired ↔ BT ↔ AirPlay ↔ USB DAC / mix mode), headphone unplug, calibration tone bypass, and `mem` suspend/resume recovery.

## 11. Implementation Phases

### Phase 1: Generic DSP Infrastructure & Open-Source Reference Provider
- **1a. Wire protocol & SHM**: Author `docs/dsp-provider-protocol.md` (MIT) and `player/shared/wire/{include/wire/,}dsp_{proto,shm}.{h,c}` (MIT) + `dsp-proto-test`.
- **1b. Reference provider**: Implement `player/dsp/reverb/` (`reverb_core.c` + standalone `musicos-dsp-reverb`, MIT) + `dsp-bench` microbenchmark.
- **1c. Daemon DSP Host & audio hook**: Add `player/daemon/dsp/{dsp_host,dsp_supervisor,dsp_config,dsp_registry}.c` (each ≤ 600 lines) with fixed-block accumulation, integer upsampling + `libswresample` crash fallback, async pre-warming, and `nice -10` before privilege drop; wire `writer.c` / `audio.c` / `decoder.c` (`nd->rate == g_eng.src_rate`) / `daemon.c` / `daemon_poll.c` / `daemon_power.c`; add `musicos-dsp` user + `/etc/musicos/dsp.d/reverb.json` in `br2-external/`.
- **1d. RPC, MIT SDK & UI**: Add `rpc_dsp.c` + `docs/frontend-protocol.md` updates, `player/sdk/` `mf_dsp.h`/`.c`, generic DSP settings page in `musicos-shell`, and `webd`/`webui` support.
- **1e. Verification & hardware measurement**: Pass all host/sanitizer/lint/audit gates (including `1x`/`4x` upsampling, fixed-block length, and crash/hang tests) and measure CPU, latency, memory, and xrun stability separately on NW-ZX300A and NW-WM1A.

### Phase 2: Optional Out-of-Tree External Bridges & Drop-in Add-on Flow
- Add confirmed drop-in DSP add-on installer (`dsp.addon_decide` + on-device modal, mirroring [RFC-0003](0003-optional-codec-addons.md)) if needed for non-SSH deployment.
- Independently develop and legally/technically review optional out-of-tree providers (such as a separate MIT-licensed `musicOS-for-walkman/sony-dsp-bridge` repository using `ABI_MODE=standalone`) strictly against the frozen Phase 1 MIT protocol, keeping all vendor-specific details outside `musicOS`.

### Phase 3: Future Extensions (Post-v1)
- Additional open-source providers (e.g., headphone crossfeed, loudness limiter, parametric software EQ for BT/AirPlay routes).
- Optional opt-in support for dual-source mix mode (`mix.c`), exclusive USB DAC, and exclusive BT Receiver routes once CPU/latency headroom is verified.
- Multi-provider chaining (beyond single-provider multi-effect chains) if justified by measured MT8590 CPU headroom.

## 12. Resolved Design Decisions

1. **Unified pipeline insertion point & margin validation**: Single DSP Host stage in `writer_thread` (`writer.c`), with `g_eng.fifo` kept at `src_rate`; runs after `cal_gain_q20`/`track_gain_q20` and before `push_ring()`, `audio_sfx_mix_route()`, `ops->write()` (`channel_dsp`), and hardware CXD3778GF PEQ/volume. Explicitly trades PR #14's ~1 s pre-FIFO margin down to the 100 ms ALSA ring and gates Phase 1 sign-off on real-device stress tests with representative PR #14-class heavy workloads.
2. **Frozen session contract & provider-owned internal pipeline**: Phase 1 supports local exclusive playback over wired `hw:0,0` (including `1x`/`2x`/`4x` integer upsampling up to 192 kHz, promoted to 32-bit wire depth when DSP is active), BT A2DP source (`1x`), AirPlay 2 sender (`1x`), and desktop SDL. A provider owns its internal effect ordering, intermediate formats, and internal block-size coordination; the host negotiates one overall `(format, in_rate, out_rate, rate_ratio, channels, fixed_block_frames)` session contract that stays **immutable for the lifetime of `session_id`** (spec changes require explicit close + stream reopen + fresh session).
3. **Frame accounting, fixed blocks, gapless & safe fallback**: `g_eng.fifo` and `pending_in` are accounted in `src_rate`, while `stream_written`, `boundary_target`, and `out_delay_frames()` are accounted in `out_rate`. `decoder_next_track()` compares `nd->rate == g_eng.src_rate`; EOF zero-pads and trims to exact `pending_in * rate_ratio`. Mid-stream faults prioritize continuous, safe, pitch-accurate playback (dry for `1x`, lazy `libswresample` for `rate_ratio > 1`) over perfectly seamless recovery.
4. **SHM, synchronization & immediate session invalidation**: Dedicated MIT `MusicosDspShm` (~65 KiB, disjoint `in_pcm`/`out_pcm`, `4096`-frame max) created via `shm_open` + immediate `shm_unlink` + `SCM_RIGHTS` (Linux 3.10.26 compatible), synchronized by lock-step 24-byte `DspBlockReq`/`DspBlockRsp` over `socketpair(AF_UNIX, SOCK_SEQPACKET)`. **Any single watchdog timeout (50 ms), `POLLHUP`, or protocol violation immediately invalidates the session and retires its SHM**; recovery always creates a fresh SHM, `socketpair`, and `session_id`.
5. **Process supervision, pre-warming & priority**: On-demand child supervision by `musicosd` (`dsp_supervisor` thread + async pre-warming at boot with 4000 ms cold-start budget, never blocking RPCs); `proc_spawn_as()` sets `nice = -10` before dropping to unprivileged `musicos-dsp` (UID/GID 3021).
6. **Per-effect schema, status & headroom**: Dedicated `dsp.*` RPC domain + `MF_EXT_DSP`/`mf_dsp.h` using RFC-0002's declarative descriptor model extended with `float`/`step`/`unit`, per-effect `supported_sample_rates`/`supported_routes`/`headroom_db`, and per-effect runtime `effective_state` + `bypass_reason`; atomic `<config-dir>/dsp.json` separates user intent from effective runtime state.
7. **Reference provider execution**: External standalone `musicos-dsp-reverb` binary exercising the production protocol, with pure `reverb_core.c` math also linkable into `dsp-bench` to measure IPC overhead.
8. **Hardware budgets**: Separates normal real-time block budgets (≤ 0.5 ms median null-IPC, ≤ 3.0 ms avg reverb @ 44.1/48 kHz, ≤ 6–7 ms avg for heavy 4x upsampling blocks) from the 50 ms hard watchdog cutoff, verified separately on NW-ZX300A and NW-WM1A with 0 xruns over 10-min soak.
9. **Add-on trust model & ABI decoupling**: Built-ins in `/etc/musicos/dsp.d/`, optional add-ons in `/opt3/musicOS/addons/dsp/<id>/` supporting `ABI_MODE=buildroot` (`BUILDROOT_VERSION` guard) and `ABI_MODE=standalone` (for static or self-bootstrapping external bridges) with `system.opt_usage`/`system.opt_reset` integration, zero auto-execution from `/contents/`, and RFC-0003 confirmation parity for drop-in installs.
