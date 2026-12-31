<!-- SPDX-License-Identifier: MIT -->
# musicOS Generic DSP Provider Protocol (v1)

This document is the normative wire specification for external audio DSP
providers hosted by `musicosd` (see [RFC-0004](rfcs/0004-generic-dsp-providers.md)).
It is licensed under the MIT License so independent and third-party providers
may implement it cleanly without linking against `musicosd` internals.

Companion pure ISO C99 headers live in `player/shared/wire/include/wire/`:
- [`wire/dsp_shm.h`](../player/shared/wire/include/wire/dsp_shm.h)
- [`wire/dsp_proto.h`](../player/shared/wire/include/wire/dsp_proto.h)

---

## 1. Process Lifecycle & Transport (Linux 3.10.26 Compatible)

### 1.1 Launch & Control Socket
1. The host (`musicosd`) creates a listening `AF_UNIX` `SOCK_STREAM` socket
   (e.g., `/run/musicos/dsp/musicos-dsp-<pid>-<seq>.sock`, mode `0600`, owned
   by the provider UID on device) and spawns the provider executable with:
   ```text
   <exec> --ctrl-sock <socket-path>
   ```
2. The provider connects to `<socket-path>` within the cold-start budget
   (`DSP_START_TIMEOUT_MS = 4000` ms).
3. The host calls `accept()` and verifies `SO_PEERCRED` (`cred.pid == child_pid`).
4. Control-plane messages are UTF-8 **newline-delimited JSON (NDJSON)** objects,
   maximum `DSP_CTRL_MAX_LINE = 65536` bytes per line including `\n`.
5. Every request carries an integer `"id"` and string `"method"`; the provider
   replies with a JSON object carrying the matching `"id"` and `"ok": true|false`.
   On error (`"ok": false`), include `"error": "<short message>"`.

### 1.2 Shared Memory & Doorbell Data Plane
To remain compatible with stock Linux `3.10.26` (which predates `memfd_create`),
the host allocates data-plane shared memory as follows:
1. `shm_open("/musicos-dsp-...", O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600)`
2. `ftruncate(shm_fd, MUSICOS_DSP_SHM_TOTAL_BYTES)`
3. **Immediate `shm_unlink()`** so no `/dev/shm` files leak if either process
   receives `SIGKILL`.
4. Create a `socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv)`.
5. Send `[shm_fd, sv[1]]` as `SCM_RIGHTS` ancillary data attached to the
   `dsp.session_open` NDJSON line.

No process-shared mutexes or futexes are ever placed in SHM.

---

## 2. Shared Memory & Doorbell Binary Layout

All integers are little-endian. Total SHM size is `MUSICOS_DSP_SHM_TOTAL_BYTES`
(`64 + 2 * 32768 = 65600` bytes). `in_pcm` and `out_pcm` are disjoint,
64-byte-aligned 32 KiB buffers (`MUSICOS_DSP_MAX_FRAMES = 4096`, stereo, 4 B/sample).

```c
#define MUSICOS_DSP_SHM_MAGIC    0x4D445350u /* "MDSP" */
#define MUSICOS_DSP_SHM_VERSION  1u
#define MUSICOS_DSP_MAX_FRAMES   4096u
#define MUSICOS_DSP_MAX_CHANNELS 2u
#define MUSICOS_DSP_BUF_BYTES    (MUSICOS_DSP_MAX_FRAMES * MUSICOS_DSP_MAX_CHANNELS * 4u)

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
    uint32_t out_rate;    /* output sample rate (Hz) = in_rate * rate_ratio */
    uint32_t channels;    /* 2 */
    uint32_t max_frames;  /* <= MUSICOS_DSP_MAX_FRAMES (per direction) */
    uint32_t in_offset;   /* byte offset to in_pcm (64, 64-byte aligned) */
    uint32_t out_offset;  /* byte offset to out_pcm (64 + 32768, 64-byte aligned) */
    uint32_t reserved[6];
} MusicosDspShmHeader;    /* 64 bytes */
```

### Lock-Step Doorbell Packets (`SOCK_SEQPACKET`)
Strictly one request is in flight per session at any time:

```c
#define DSP_BLOCK_FLAG_RESET   (1u << 0) /* flush internal filter/delay state before processing */
#define DSP_BLOCK_FLAG_DRAIN   (1u << 1) /* zero-padded EOF tail drain */
#define DSP_BLOCK_FLAG_BYPASS  (1u << 2) /* pass input cleanly while keeping state warm */

#define DSP_RSP_FLAG_BYPASSED  (1u << 0) /* provider passed audio unmodified */
#define DSP_RSP_FLAG_CLIPPED   (1u << 1) /* provider clamped output peaks */

typedef struct {
    uint32_t session_id;
    uint32_t seq;
    uint32_t frames;      /* 1..max_frames; exact fixed_block_frames when fixed */
    uint32_t flags;
    uint64_t param_gen;   /* latest committed control-plane config generation */
} DspBlockReq;            /* 24 bytes */

typedef struct {
    uint32_t session_id;
    uint32_t seq;
    uint32_t out_frames;     /* MUST equal req.frames * rate_ratio (<= max_frames) */
    uint32_t latency_frames; /* current algorithmic delay in out_rate frames */
    int32_t  status;         /* 0 = OK, <0 = provider error */
    uint32_t flags;
} DspBlockRsp;            /* 24 bytes */
```

### Mandatory Safety & Immutability Rules
1. **Frozen Session Contract**: Once `dsp.session_open` succeeds, the negotiated
   overall `(format, in_rate, out_rate, rate_ratio, channels, fixed_block_frames, max_frames)`
   tuple is **immutable** for the lifetime of `session_id`. Providers MUST NOT
   silently change output rate, format, channel count, or block size mid-session.
2. **Provider-Owned Internal Pipeline**: For multi-effect providers, the provider
   exclusively owns internal effect ordering, intermediate formats/buffers,
   inter-effect headroom, and internal block-size coordination behind the single
   overall session I/O contract.
3. **Immediate Session Invalidation on Timeout or Violation**:
   - The host hard watchdog cutoff is `DSP_BLOCK_WATCHDOG_MS = 50` ms.
   - Any single timeout, `POLLHUP`/EOF, `status < 0`, or contract violation
     (`session_id`/`seq` mismatch, `out_frames != req.frames * rate_ratio`, or
     `out_frames > max_frames`) **immediately invalidates the session**.
   - The host MUST NOT write another block to the retired session's SHM while
     the provider may still be reading or writing it. Recovery MUST allocate a
     fresh SHM object, `socketpair`, and `session_id`.
4. **Float Sanitization**: For `DSP_FMT_F32_LE`, the host sanitizes `NaN`/`±Inf`
   to `0.0f` and clamps to `[-1.0f, +1.0f]` before converting back to `int32_t`.

---

## 3. Control-Plane NDJSON Reference

### 3.1 `dsp.hello`
Host → Provider:
```json
{"id":1,"method":"dsp.hello","params":{"protocol_version":1}}
```
Provider → Host:
```json
{
  "id": 1,
  "ok": true,
  "protocol_version": 1,
  "provider_id": "reverb",
  "name": "Stereo Reverb",
  "version": "1.0.0",
  "vendor": "musicOS",
  "capabilities": {
    "formats": ["s32le", "f32le"],
    "sample_rates": [44100, 48000, 88200, 96000, 176400, 192000],
    "channels": [2],
    "block_mode": "flexible",
    "min_block_frames": 64,
    "max_block_frames": 2048,
    "preferred_block_frames": 512,
    "block_frames_by_rate": {},
    "supports_drain": true,
    "realtime_safe_params": true
  },
  "effects": [
    {
      "id": "reverb",
      "title": "Reverb",
      "description": "Freeverb-style stereo room reverb",
      "default_enabled": true,
      "supported_sample_rates": [44100, 48000, 88200, 96000, 176400, 192000],
      "supported_routes": ["wired", "bt", "airplay", "sim", "mix", "usbdac", "btsink"],
      "changes_output_rate": false,
      "rate_ratios": {},
      "headroom_db": -1.5,
      "host_apply_headroom": false,
      "params": [
        {"key":"preset","title":"Preset","type":"enum","default":"room","values":["room","hall","studio","custom"],"labels":["Room","Hall","Studio","Custom"]},
        {"key":"room_size","title":"Room Size","type":"float","default":0.5,"min":0.0,"max":1.0,"step":0.05},
        {"key":"wet_pct","title":"Wet Mix","type":"int","unit":"%","default":25,"min":0,"max":100,"step":1},
        {"key":"freeze","title":"Freeze","type":"bool","default":false}
      ]
    }
  ]
}
```
Validation rules:
- `provider_id` and `effects[].id` MUST match `^[a-z0-9][a-z0-9_-]{0,31}$`.
- `params[].key` MUST match `^[a-zA-Z0-9][a-zA-Z0-9._-]{0,47}$`.
- Limits: max `8` effects per provider, max `16` params per effect, max `8` enum values per param.
- `block_mode`: `"flexible"` or `"fixed"`. When `"fixed"`, `block_frames_by_rate` maps decimal string input rates (e.g. `"44100": 512`) to exact input block frame counts.
- `rate_ratios`: optional map of decimal string input rates to integer upsampling ratios (`1`, `2`, or `4`, with `in_rate * ratio <= 192000`) used by the host for lock-free output-rate prediction before stream open.

### 3.2 `dsp.session_open` (+ `SCM_RIGHTS`: `[shm_fd, data_fd]`)
Host → Provider (with `[shm_fd, data_fd]` attached via `SCM_RIGHTS`):
```json
{
  "id": 2,
  "method": "dsp.session_open",
  "params": {
    "session_id": 1,
    "format": "s32le",
    "in_rate": 44100,
    "expected_out_rate": 44100,
    "channels": 2,
    "route": "wired",
    "max_block_frames": 2048,
    "shm_bytes": 65600,
    "effects": [
      {"id": "reverb", "enabled": true, "params": {"wet_pct": 25}}
    ]
  }
}
```
Provider → Host:
```json
{
  "id": 2,
  "ok": true,
  "out_rate": 44100,
  "rate_ratio": 1,
  "out_format": "s32le",
  "out_channels": 2,
  "fixed_block_frames": 0,
  "latency_frames": 0,
  "headroom_db": -1.5,
  "effect_states": [
    {"id": "reverb", "effective_state": "active", "bypass_reason": ""}
  ]
}
```
- `fixed_block_frames == 0` indicates flexible block sizing (`1..max_block_frames`).
- `effective_state` is one of `"active"`, `"off"`, or `"bypassed"`.
- Standard `bypass_reason` tokens: `""`, `"unsupported_format"`, `"route_unsupported"`, `"calibration"`, `"mix_mode"`, `"unavailable"`.
- If `out_rate != expected_out_rate`, `out_format != format`, `out_channels != channels`, or `rate_ratio` violates `out_rate == in_rate * rate_ratio`, the host rejects and closes the session.

### 3.3 `dsp.set_config`
Host → Provider:
```json
{
  "id": 3,
  "method": "dsp.set_config",
  "params": {
    "param_gen": 2,
    "effects": [
      {"id": "reverb", "enabled": true, "params": {"wet_pct": 40}}
    ]
  }
}
```
Provider → Host:
```json
{
  "id": 3,
  "ok": true,
  "param_gen": 2,
  "needs_reopen": false,
  "latency_frames": 0,
  "headroom_db": -1.5,
  "effect_states": [
    {"id": "reverb", "effective_state": "active", "bypass_reason": ""}
  ]
}
```
If applying the new configuration would alter the frozen session contract (for
example, enabling or disabling an upsampling effect that changes `out_rate` or
`fixed_block_frames`), the provider MUST keep the running session contract
unchanged and reply with `"needs_reopen": true` (and optional `"next_out_rate"` /
`"next_fixed_block_frames"`). The host then closes the session, reopens the
audio stream at the audible position, and opens a fresh session.

### 3.4 `dsp.session_reset`, `dsp.session_close`, `dsp.ping`, `dsp.shutdown`
- `dsp.session_reset`: `{"id":4,"method":"dsp.session_reset","params":{"session_id":1}}` → `{"id":4,"ok":true}`
- `dsp.session_close`: `{"id":5,"method":"dsp.session_close","params":{"session_id":1}}` → `{"id":5,"ok":true}` (provider unmaps SHM and closes `data_fd`)
- `dsp.ping`: `{"id":6,"method":"dsp.ping","params":{}}` → `{"id":6,"ok":true}`
- `dsp.shutdown`: `{"id":7,"method":"dsp.shutdown","params":{}}` → `{"id":7,"ok":true}` (provider exits cleanly with status `0`)
