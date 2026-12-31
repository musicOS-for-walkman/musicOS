# Frontend Control-Plane Protocol v2

<!-- SPDX-License-Identifier: MIT -->
This specification and its original musicOS protocol examples are licensed under the [MIT License](../LICENSES/MIT.txt). Third-party material retains its respective license.

- **Protocol version**: `2`
- **Source of truth**: This document is the authoritative wire specification for `musicosd` control-plane IPC.
- **Verification**: `python3 scripts/arch-check.py` (**A15**) verifies every method listed in §5 against the C dispatch tables under `player/daemon/rpc/rpc_*.c`. Any drift fails `make -C player lint`.

> [!WARNING]
> **Work in progress**: This protocol is under active development. Methods, payload fields, and event schemas may change frequently without backwards compatibility.

---

## 1. Transport & Framing

| Property | Contract |
|---|---|
| Endpoint | `/run/musicos/core.sock` (private temporary path on desktop hosts), `AF_UNIX` `SOCK_STREAM`, mode `0660` |
| Framing | One UTF-8 JSON object per line, terminated by `\n` (`\r\n` accepted); max request size **2 MiB** (`RPC_MAX_LINE`), enough for `queue.set` with 50,000 tracks; the daemon sends at most ~350 KiB per frame at that size (SDK limit 512 KiB) |
| Concurrency | Up to 8 concurrent connections (`RPC_MAX_CLIENTS`); 200 ms `SO_RCVTIMEO` / `SO_SNDTIMEO` per client so slow readers never stall the daemon |
| In-process transport | Host tests and WASM run the exact same framing and dispatch over an in-memory duplex ring (`rpc_inproc`) |
| PCM audio | Never carried over the control socket; read-only SHM tap (see §8) |

The first request on every connection must be `session.hello`; any business method sent before handshake returns `NOT_HELLO`.

## 2. Handshake (`session.hello`)

Request parameters: `protocol_version: 2` (integer, must equal `2`), `client` (string), `role` (`primary` | `controller` | `observer` | `webd`), and `subscribe` (array of event names, or `["*"]` for all events).

- **Version mismatch or missing**: returns `PROTOCOL_UNSUPPORTED` (payload includes supported version `2`) and closes the connection.
- **Role permissions**:
  - `observer`: strictly read-only; rejects all mutating (`W`) methods and `frontend.ack` with `ROLE_TAKEN`.
  - `controller`: full read access plus all user `W` methods.
  - `primary`: unique per daemon instance (second caller gets `ROLE_TAKEN`); the only role permitted to call `frontend.ack`.
  - `webd`: restricted service role for `musicos-webd`; verified via `SO_PEERCRED` (only `musicos-web` UID 3020 or `root`, otherwise `ROLE_TAKEN`) and confined to an explicit method whitelist (blocks shutdown, frontend switching, Wi-Fi/SSH config, storage writes, and self-approving device confirmations).
  - Re-sending `session.hello` on an already-shaken connection returns `BAD_REQUEST` (role renegotiation / privilege escalation is forbidden).
- **Response**: returns the authoritative initial snapshot — `protocol_version`, capability flags, device/panel geometry, SHM tap/scope/SFX paths (`shm_tap_path`, `shm_scope_path`, and for `primary` role `shm_sfx_path` + `sfx_epoch`), initial `session_generation`, and initial per-connection `seq` (`0`).
- **Power snapshot**: `power` contains `{state, backlight, fade, mode}` plus `battery_capacity` (percent, `-1` if unknown), `battery_mv`, and `battery_charging` when a fuel gauge is present. `state` (`active` / `dim` / `off`) is the authoritative panel state.

## 3. Request Envelope & Commit Point

```json
{
  "id": 12,
  "method": "volume.set",
  "params": {
    "value": 41,
    "op_id": "...",
    "session_generation": {
      "daemon_instance": "…16 hex…",
      "library_generation": 7,
      "queue_epoch": 3
    }
  }
}
```

- **Read vs. write**: read-only (`R`) methods omit `op_id` and `session_generation`; every mutating (`W`) method requires both. `frontend.ack` is the sole exception (`R*`): it omits `session_generation` and is validated against the in-flight transition `(event, ack_id, deadline)`.
- **Commit-point check**: all three fields of `session_generation` must match the daemon's current values, otherwise the request fails with `STALE`. Stale commands are never silently rebound to a newer generation.
- **Track identity**: targeted track actions carry the rendered `track_uid` + `path` (plus row index for duplicate queue rows). `queue.set` and `queue.set_shuffled` carry UID + path for every entry and validate the entire batch before executing.

## 4. Idempotency, Operation Ledger & Outcome Lookup

- `op_id` is unique per client intent and safe to reuse across reconnects. The daemon checks the operation ledger **before** `session_generation` validation: retrying an identical `(op_id, method, params)` replays the recorded terminal outcome or returns `BUSY` without re-executing side effects (even if the original operation advanced `queue_epoch`). Reusing an `op_id` with different parameters returns `BAD_PARAMS`.
- Mutating replies include `op_id` and status (`pending` / `applied` / `rejected` / `not_executed`).
- Query recorded outcomes via **`system.op_result`** (`params.op_id`, optional `daemon_instance`). Terminal entries are retained for at least 60 s. After a brief disconnect on the same `daemon_instance`, in-flight operations remain `PENDING` until resolved via `system.op_result`; if the daemon restarted or the entry expired, clients report `OUTCOME_UNKNOWN` and must not auto-retry under the same ID.

## 5. Methods

`R` = read-only (no commit point), `W` = mutating (requires `op_id` + `session_generation`), `R*` = special handshake/service call without `session_generation`. Mutating classification is enforced by `rpc_method_is_mutating()` in [`player/daemon/rpc/rpc_ack.c`](../player/daemon/rpc/rpc_ack.c).

| Method | Kind | Description |
|---|---|---|
| `session.hello` | R | Handshake and initial authoritative snapshot (§2) |
| `session.ping` | R | Liveness probe: `{"ok":true,"uptime_ms"}` |
| `session.get` | R | Current role, client name, and subscription filter |
| `session.set` | W | Update persistent session settings |
| `session.subscribe` | R | Update event subscription (`["*"]` or explicit event names) |
| `state.snapshot` | R | Full authoritative state snapshot + `session_generation` + `seq` |
| `system.info` | R | Daemon PID, instance ID, primary owner, protocol version |
| `system.op_result` | R | Query terminal status of an `op_id` |
| `system.shutdown` | W | Initiate clean power-off (acceptance ≠ completion) |
| `system.enter_ums` | W | Request entering USB Mass Storage export |
| `system.switch_frontend` | W | Request launcher hot-swap by manifest `id` (or registered canonical path) in `/etc/musicos/frontends.json` |
| `system.opt_usage` | R | On-demand `/opt3` (or host state dir) partition usage and per-category breakdown (firmware, cache, library, add-ons, settings, system) |
| `system.opt_reset` | W | Selective reset of user-chosen `/opt3` categories (`cache`, `library`, `addons`, `settings`; optional `reboot`, default `1`; `primary` / `controller` only) |
| `playback.play` | W | Start playback |
| `playback.pause` | W | Pause playback |
| `playback.toggle` | W | Toggle play/pause |
| `playback.stop` | W | Stop playback |
| `playback.next` | W | Next track |
| `playback.prev` | W | Previous track |
| `playback.seek` | W | Seek to `position_ms` |
| `playback.set_mode` | W | Set playback mode (`seq` / `shuffle` / `one` / `pause`) |
| `queue.get` | R | Paginated queue read (checked against commit point or `STALE`) |
| `queue.set` | W | Replace entire queue (validated per-item UID + path); optional `origin`, see below |
| `queue.set_shuffled` | W | Replace queue in shuffled order (validated as a batch) |
| `queue.play_index` | W | Play specific queue row |
| `queue.set_repeat` | W | Set repeat mode |
| `queue.set_shuffle` | W | Toggle shuffle mode |
| `volume.get` | R | Hardware volume (`0..120`) and step metadata |
| `volume.set` | W | Set absolute hardware volume |
| `volume.step` | W | Step volume (`dir: 1/-1`) |
| `volume.set_loudness` | W | Toggle loudness normalization or set target LUFS |
| `loudness.get` | R | Read track loudness analysis result |
| `loudness.request` | W | Queue loudness analysis for a track |
| `library.list` | R | Paginated library query (filter / sort / window) |
| `library.stats` | R | Track, artist, and album counts plus scan status |
| `library.dirs` | R | Library root directories and ignored-folder list |
| `library.playlists` | R | List indexed `.m3u` playlists |
| `library.playlist_tracks` | R | Read playlist tracks at commit point |
| `library.playlist_refresh` | W | Re-index `.m3u` playlists |
| `library.scan` | W | Trigger incremental library scan |
| `library.rebuild` | W | Clear library database and trigger full rescan |
| `library.scan_status` | R | Current scan progress |
| `library.set_dir_ignored` | W | Toggle ignore status for a directory |
| `settings.get` | R | Read setting value by `key` |
| `settings.schema` | R | Settings schema for data-driven UI rendering |
| `settings.set` | W | Write setting value |
| `storage.get` | R | Mount state, auto-mount toggle, UMS state, and `internal` / `sd` usage |
| `storage.mount` | W | Mount SD or internal storage |
| `storage.unmount` | W | Unmount storage |
| `storage.set_auto_mount` | W | Toggle SD auto-mount |
| `storage.ums` | W | Runtime UMS control (`start` / `stop` / `recover`) |
| `power.get` | R | Power configuration and current state |
| `power.battery` | R | Battery percentage, voltage, and charging state |
| `power.set` | W | Update single display/backlight power field |
| `power.set_config` | W | Commit full `power.conf` (schema v2) |
| `power.set_screen` | W | Request target panel state |
| `power.poke` | W | Record user activity (wake / reset idle timer) |
| `power.dialog_closed` | W | Notify daemon that the power dialog was dismissed |
| `route.get` | R | Active output route and mixer sources |
| `route.set_mix` | W | Adjust dual-source mixer fader |
| `audio.set_mix` | W | Toggle dual-source mixing |
| `audio.set_mix_format` | W | Set mixer sample format |
| `display.get` | R | Display / GPU scene switches and thumbnail policy |
| `display.set` | W | Write display settings |
| `region.get` | R | Timezone, locale, 12/24 h format, status-bar clock toggle, NTP auto-sync toggle, and sync status |
| `region.set` | W | Update and persist `timezone` / `locale` / `clock_24h` / `statusbar_clock` / `ntp_auto` (`region.conf`) |
| `region.set_time` | W | Set system clock manually (`epoch_s`, syncs RTC on device; `NOT_SUPPORTED` on desktop) |
| `region.ntp_sync` | W | Trigger async NTP time sync (`BUSY` if already running) |
| `bt.get` | R | Bluetooth adapter, peer list, negotiated/preferred codec, LDAC quality, auto-off timer, and pending codec add-on drop-in status |
| `bt.power` | W | Power Bluetooth adapter on/off |
| `bt.scan` | W | Start/stop device discovery |
| `bt.pair` | W | Pair with peer |
| `bt.connect` | W | Connect or disconnect peer |
| `bt.forget` | W | Remove paired device (`address`) |
| `bt.set_auto_off` | W | Set idle auto-off timeout in seconds (`bt.conf`) |
| `bt.set_codec` | W | Set preferred A2DP codec (`auto`/`LDAC`/`aptX-HD`/`aptX`/`AAC`/`SBC`) and LDAC quality (`abr`/`hq`/`sq`/`mq`), hot-switching when connected |
| `bt.addon_decide` | W | Confirm (`apply-install`/`apply-remove`) or cancel and delete a pending BlueALSA codec add-on drop-in (`action: "install"\|"remove"`, `confirm: 0\|1`; `primary` / `controller` only) |
| `wifi.get` | R | Wi-Fi status, scan results, saved networks, and wireless SSH state |
| `wifi.power` | W | Toggle Wi-Fi power (`on: 0\|1`, default off, persisted in `prefs.json`) |
| `wifi.scan` | W | Trigger active 2.4 GHz scan |
| `wifi.connect` | W | Connect to `ssid` (optional `psk`, stored as PBKDF2 hash and never echoed or logged) |
| `wifi.disconnect` | W | Disconnect current Wi-Fi network |
| `wifi.forget` | W | Remove saved Wi-Fi network (`ssid`) |
| `wifi.config` | W | Update `keep_awake` (suspend inhibitor) or `ssh_enabled` (pubkey SSH toggle) |
| `airplay.get` | R | AirPlay Sender status, active connection, and discovered receivers |
| `airplay.enable` | W | Toggle AirPlay Sender (`on: 0\|1`, starts/stops `musicos-airplayd` on demand) |
| `airplay.scan` | W | Trigger mDNS `_airplay._tcp.local.` discovery |
| `airplay.connect` | W | Connect to AirPlay receiver (`id`, optional `pin` never echoed or logged) |
| `airplay.disconnect` | W | Disconnect AirPlay session and restore onboard output |
| `web.get` | R | Web/MCP service status (mode, running state, URLs, pairing code, pending confirm, active lease) |
| `web.set_mode` | W | Set exposure mode (`off` / `lan` / `tunnel`; `primary` / `controller` only) |
| `web.set_high_security` | W | Toggle High Security confirmation mode (`on: 0\|1`, default `1`; `primary` / `controller` only) |
| `web.pair_start` | W | Generate 8-digit one-time browser pairing code (5 min TTL; `primary` / `controller` only) |
| `web.pair_stop` | W | Dismiss/consume active pairing code |
| `web.confirm_request` | R* | Request on-device confirmation modal (`webd` role only) |
| `web.confirm_decide` | W | Approve or deny pending confirmation (`confirm_id` + `approved: 0\|1`; `primary` / `controller` only) |
| `web.revoke_all` | W | Revoke all browser sessions and agent tokens, also while the web service is off or starting (`primary` / `controller` only) |
| `web.lease` | R* | Renew or release temporary `power_inhibit_mem` lease (`ttl_s: 0..600`; `webd` role only) |
| `web.quiesce_ack` | R* | Acknowledge storage quiesce and handle release (`quiesce_id`; `webd` role only) |
| `btsink.get` | R | Bluetooth A2DP Receiver status |
| `btsink.set` | W | Toggle Bluetooth Receiver or select codec |
| `btsink.forget` | W | Remove paired receiver peer (`address`) |
| `btsink.scope` | R | External BT input oscilloscope samples (JSON array) |
| `usbdac.get` | R | USB DAC status |
| `usbdac.set` | W | Toggle USB DAC or update parameters |
| `usbdac.set_buffer` | W | Set USB DAC latency buffer preset |
| `usbdac.scope` | R | External USB DAC oscilloscope samples (JSON array) |
| `eq.get` | R | Current hardware 5-band PEQ curve, active clock family, and preamp trim |
| `eq.set_band` | W | Update single band frequency, Q, or gain |
| `eq.set_preamp` | W | Configure auto/manual preamp |
| `eq.set_curve` | W | Commit full 5-band curve (including `view`) |
| `eq.apply` | W | Asynchronously write curve to CXD3778GF tone RAM (`pending: true`; terminal state via `op.finished` / `system.op_result`) |
| `eq.restore` | W | Asynchronously restore stock/identity tone table and reset curve |
| `eq.apply_result` | R | Query tone-table write result by `seq` |
| `eq.profile_list` | R | List saved per-headphone EQ profiles and active profile |
| `eq.profile_load` | W | Load profile (applies to hardware by default) |
| `eq.profile_save` | W | Save current curve as new profile (`name`) or overwrite existing (`id`) |
| `eq.profile_rename` | W | Rename EQ profile |
| `eq.profile_delete` | W | Delete EQ profile |
| `artwork.resolve` | R | Decode and scale cover art into cached `.argb` file (§8) |
| `frontend.ack` | R* | Acknowledge screen or suspend transition (`event` + `id` matching event `ack_id`; `primary` only) |
| `frontend.settings_register` | W | Register declarative custom setting schema for `namespace` and return persisted values (`primary` / `controller` only; [RFC-0002](rfcs/0002-frontend-custom-settings.md)) |
| `frontend.prefs_get` | R | Read custom setting schema and persisted values for one `namespace`, or list all registered frontends when omitted |
| `frontend.prefs_set` | W | Validate, merge, and atomically persist custom `values` for `namespace` (`primary` / `controller` / `webd`; emits `frontend.prefs_changed`) |
| `dsp.get` | R | Current external DSP provider snapshot: `available`, `enabled`, `selected_provider`, `active_provider`, `state`, `bypass_reason`, `latency_frames`, `latency_ms`, `in_rate`, `out_rate`, `headroom_db`, `error`, `providers[]` effect/parameter schemas, opt-in extra `routes` (`mix`/`usbdac`/`btsink`), and pending drop-in `addon` status ([RFC-0004](rfcs/0004-generic-dsp-providers.md)) |
| `dsp.set_enabled` | W | Toggle master DSP enable (`enabled: true\|false`); persists preference and starts/bypasses selected provider (`primary` / `controller` / `webd`; emits `dsp.changed`) |
| `dsp.select` | W | Select active DSP provider (`provider_id`), preserving per-provider saved parameters (`primary` / `controller` / `webd`; emits `dsp.changed`) |
| `dsp.set_effect` | W | Update one effect's `enabled` flag and/or `params` map for `provider_id`/`effect_id` (`BAD_PARAMS` on unknown key or out-of-range value; `primary` / `controller` / `webd`; emits `dsp.changed`) |
| `dsp.reset` | W | Reset one effect (`effect_id`) or an entire provider (`provider_id`) back to declared defaults (`primary` / `controller` / `webd`; emits `dsp.changed`) |
| `dsp.set_routes` | W | Toggle optional Phase 3b extra-route DSP opt-in switches (`mix`, `usbdac`, `btsink`; each default `false`; 1x same-rate; `primary` / `controller` / `webd`; emits `dsp.changed`) |
| `dsp.addon_decide` | W | Confirm (`apply-install`/`apply-remove`) or cancel and delete a pending DSP provider add-on drop-in (`provider_id`, `action: "install"\|"remove"`, `confirm: 0\|1`; `primary` / `controller` only; emits `dsp.changed`) |
| `dsp.addon_remove` | W | Directly uninstall an installed third-party DSP provider add-on (`provider_id`; invokes `musicos-dsp-addon apply-remove` asynchronously and hot-reloads providers; `primary` / `controller` only; emits `dsp.changed`) |

### Queue origin

`queue.set` and `queue.set_shuffled` accept an optional `origin` object: the page the queue was started from, so that a frontend can go back to it. The daemon stores it with the queue, saves it with the session, and returns it as `queue.origin` in `state.snapshot` and `queue.changed` ([RFC-0007](rfcs/0007-queue-origin.md)).

| Field | Meaning |
|---|---|
| `kind` | `0` none, `1` all tracks, `2` album, `3` artist, `4` Hi-Res tracks, `5` Hi-Res album, `6` Hi-Res artist, `7` folder, `8` playlist |
| `arg` / `arg2` | Album, artist, folder path or playlist path / album artist |
| `scroll_y` / `parent_scroll_y` | Scroll offset of that page / of the page above it |
| `trail` | Up to 255 bytes without line breaks that the frontend writes and reads for the rest of the route. The daemon does not interpret it, and another frontend must ignore text it does not understand |

`queue.set` also accepts `focus` (the tapped row), which is not returned. A `queue.set` without `origin` clears it.

## 6. Events

Wire format (no `id` field):

```json
{"event":"<name>","seq":1,"session_generation":{...},"data":{...}}
```

| Event | Trigger | Payload Summary |
|---|---|---|
| `state.heartbeat` | Every 5 s | Connection liveness and `seq` watermark |
| `playback.state` | Playback state change | State, current track, playback mode |
| `playback.position` | Playback progress (≥ 1 Hz) | `position_ms` / `duration_ms` |
| `queue.changed` | Queue, shuffle, or repeat change | Updated queue summary, including `origin` |
| `volume.changed` | Volume change | `value`, `source` (`key` / `avrcp` / `client`) |
| `artwork.ready` | Background thumbnail decode finished | Request source `path`, `side` |
| `bt.changed` | Bluetooth state change | Adapter, peer connection, active codec |
| `wifi.changed` | Wi-Fi state change | `state` / `powered` / `connected` / `ssid` / `ip` / `rssi` / `ssh_running` |
| `airplay.changed` | AirPlay Sender state change | `state` / `enabled` / `connected` / `streaming` / `current_id` / `current_name` / `codec` / `sample_rate` |
| `web.changed` | Web/MCP service state change | Same shape as `web.get` |
| `web.confirm` | On-device confirmation requested | `confirm_id` / `kind` / `name` / `scopes` / `code` / `source` / `ttl_s` |
| `web.confirm_result` | Confirmation decided or expired | `confirm_id`, `decision` (`approved` / `denied` / `expired`) |
| `web.quiesce` | Storage quiesce requested before UMS/unmount | `quiesce_id`, `storage_busy` |
| `web.revoke_all` | All sessions/tokens revoked on device | `reason` |
| `eq.changed` | EQ curve, clock family, or apply state change | Same shape as `eq.get` |
| `dsp.changed` | DSP enabled state, active provider, per-effect effective state, bypass reason, rate, error, or params change | Same shape as `dsp.get` |
| `power.battery` | Sampled fuel-gauge update | Percentage, millivolts, charging state |
| `power.screen_off` | Panel power-off transition | `ack_id`, target state |
| `power.screen_on` | Panel power-on transition | `ack_id`, target state |
| `power.suspend_resume` | Post-suspend EGL rebuild handshake | `ack_id` |
| `power.screen_applied` | Transition finalized | Original event name, `ack_id`, `acked` |
| `toast` | User notification | Message text and severity |
| `frontend.prefs_changed` | Custom frontend preferences updated | `namespace`, full merged `values` object |
| `op.finished` | Async daemon operation completed | `op_id`, terminal state |

`seq` increments monotonically per connection and advances only for events matching that connection's subscription filter, so filtered clients never observe false gaps. Clients check continuity starting from `snapshot.seq + 1`. On a `seq` gap, buffer overflow, `STALE`, heartbeat timeout, or disconnect, clients enter resync: keep rendering the previous committed view read-only, pull a fresh `state.snapshot` and paginated lists, buffer incoming post-snapshot events, and commit atomically once all pages match the same generation. If a non-blocking server event write encounters a partial-frame `EAGAIN`, the daemon closes that connection rather than corrupting NDJSON framing.

## 7. Error Codes

| Code | Meaning | Client Action |
|---|---|---|
| `PROTOCOL_UNSUPPORTED` | `protocol_version` is not `2` | Log and disconnect |
| `NOT_HELLO` | Business method sent before `session.hello` | Send `session.hello` first |
| `ROLE_TAKEN` | `primary` already claimed, `observer` sent `W`, or non-`primary` sent `frontend.ack` | Wait for handoff or switch role |
| `BAD_REQUEST` | Malformed JSON or missing `method` | Fix caller |
| `BAD_PARAMS` | Missing/wrong field types, or `op_id` reused with different params | Abort submission |
| `METHOD_NOT_FOUND` | Unregistered method name | Fix caller |
| `STALE` | Commit point, track identity, or transition expired | Resync authoritative state |
| `BUSY` | Ownership conflict or in-flight operation busy | Wait or query existing operation |
| `OVERLOAD` / `TOO_LARGE` | Queue (50,000 tracks) or 2 MiB request limit exceeded | Back off or split request |
| `NOT_FOUND` | Target track or artwork does not exist | Render placeholder |
| `NOT_SUPPORTED` | Feature disabled or unsupported on current target | Mark unavailable |
| `NOT_READABLE` / `IO_ERROR` | Filesystem or hardware I/O error | Recover per domain |
| `OUTCOME_UNKNOWN` | Previous operation outcome cannot be verified | Query & resync; do not auto-retry |
| `INTERNAL` | Unclassified daemon error | Log and report |

## 8. Data-Plane Contracts

### PCM Visualizer Tap (`MusicosTapShm`)

Defined in `player/shared/wire/include/wire/tap_shm.h`: a read-only POSIX shared-memory ring with `magic = 0x4D544150` (`"MTAP"`), `version = 1`, `sample_rate`, `channels = 2`, `active_sources` bitmask (bit 0 local / bit 1 usbdac / bit 2 btsink / mix), `ring_frames = 32768`, monotonic `write_frame`, `peak_l`/`peak_r`, and monotonic mixer saturation counter `clip_seq`, followed by `pcm[32768 * 2]` (interleaved S16 stereo). Consumers read via `tap_reader_read()` / `tap_reader_meter()` and must never write to the mapping.

### Frontend SFX PCM Ring (`MusicosSfxShm`)

Defined in `player/shared/wire/include/wire/sfx_shm.h` ([RFC-0001](rfcs/0001-frontend-sfx-shm.md)): a frontend-to-daemon POSIX shared-memory ring (`<tap>-sfx`, mode `0600`) with `magic = 0x4D534658` (`"MSFX"`), `version = 1`, fixed wire format `sample_rate = 48000`, `channels = 2`, `ring_frames = 8192` (~170.7 ms, 32 KiB payload), atomic `session_epoch`, `write_frame`, `read_frame`, and `dropped_writes`, followed by `pcm[8192 * 2]` (interleaved S16 stereo). Only the active `primary` frontend receives `shm_sfx_path` + `sfx_epoch` and writes non-blocking bursts via `mf_sfx_write_pcm()` (`sfx_writer_write()`); `musicosd` resamples via `libswresample` when needed and mixes according to `sound.ui_sfx` and per-route gates (`sound.ui_sfx_wired` default `1`, `sound.ui_sfx_bt` default `0`, `sound.ui_sfx_airplay` default `0`). On primary frontend switch, `musicosd` bumps `session_epoch` and discards stale frames.

### Cover Art Cache (`artwork.resolve`)

`artwork.resolve` decodes, crops, and scales album art to `max_side` (`32..1024`, default `448`) into `<config-dir>/cache/art/<fnv1a(src):08x>-<side>-<mtime:llx>-<size:llx>.argb` containing `side * side * 4` bytes in **B,G,R,A** byte order. Response: `{"path","width","height","stride","bytes","format":"argb8888","cached"}`. With `nowait: true`, cache misses return `{"pending":1}` and emit `artwork.ready` once ready. Note that `artwork.ready.data.path` carries the **original requested source path** (not the cache filename); calling `artwork.resolve` again returns the cached `.argb` path immediately.

### WASM Preload Manifest

For `make -C player wasm`, preloaded assets (fonts, demo audio, frame image) are configured via `--preload-file` in `player/Makefile`; the Frontend SDK depends only on the wire protocol, not on the manifest layout.

## 9. Deadlines

| Metric | Budget |
|---|---|
| Single RPC handler / control loop slice | ≤ 25 ms |
| Request to full reply | ≤ 5 s |
| Event delivery | ≤ 1 s |
| Heartbeat interval / disconnect timeout | 5 s / 12 s |
| Single resync pull / total resync budget | 5 s / 30 s |
| Operation terminal outcome retention | ≥ 60 s |
| Screen ACK window | 500 ms (retry ≤ 1 s, converge/degrade ≤ 15 s) |

## 10. Change Process

1. Adding or renaming any method, event, or field requires updating both this document and `player/daemon/rpc/rpc_*.c` in the same commit with `arch-check.py` (**A15**) passing.
2. Breaking changes (renames, removed fields, semantic changes) require a protocol version bump rather than keeping silent aliases on the wire.
3. Every new mutating (`W`) method must define its `op_id` behavior, `session_generation` checks, `STALE` conditions, and emitted events before merging.
