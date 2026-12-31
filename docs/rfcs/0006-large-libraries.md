# RFC-0006: Libraries of up to 50,000 Tracks

- **Status**: Implemented (shipped in `main` via #12; an earlier build with the same design runs on an NW-ZX300A, NW-WM1A check pending)
- **Date**: 2026-12-30
- **Scope**: `player/daemon/library/`, `player/daemon/core/`, `player/daemon/rpc/`, `player/shared/wire/` (MIT), `player/sdk/` (MIT), `player/frontends/lvgl/`, `player/tools/ctl/`, `docs/frontend-protocol.md`

## 1. Context

The daemon, the SDK and the touch UI each stop at 4096 tracks. Files past that are indexed in the database but never shown or played. A large SD card holds several times as many.

Raising the number alone does not work. A track row is about 2 KiB of fixed arrays in the daemon and again in each frontend, and a `queue.set` or a snapshot for a full library no longer fits in one 256 KiB frame.

## 2. Track rows (SDK source change)

The strings in `MfTrackInfo` and `MfQueueItem` change from `char name[N]` to `const char *`. They point into a string pool that belongs to the library replica (`wire/strpool.h`), where equal artist, album and cover strings are stored once.

What a frontend has to know:

- The strings are never NULL.
- They are valid until the next view commit (`mf_tick()` or `mf_close()`), also in a copy made by `mf_lib_track_at()`. Before, that copy could be kept. Code that keeps one must now copy the strings it needs.
- `sizeof(info.title)` is now the size of a pointer.
- A queue made with `mf_lib_make_queue_item()` must be sent before the next `mf_tick()`.

`MF_API_VERSION` stays 1: no function or JSON name changes, and most code that only reads the fields compiles as before. Raise it if a new number is preferred for a lifetime change.

New function: `mf_transport_unix_wait()` keeps trying to connect while the daemon is still loading the library.

## 3. Frame sizes

| Direction | Before | Now | Largest expected use |
| --- | --- | --- | --- |
| Client to daemon (`RPC_MAX_LINE`) | 256 KiB | 2 MiB | `queue.set` with an index and a uid per track, about 1.25 MB |
| Daemon to client (SDK limit) | 256 KiB | 512 KiB | snapshot or `queue.changed`, about 350 KiB |

No method, event or field changes, and `RPC_PROTOCOL_VERSION` stays 2. A client with its own reader and a 256 KiB limit keeps working until a queue holds roughly 45,000 rows; it should allow 512 KiB.

An event can now be larger than the socket buffer. The daemon waits for a client that has already taken part of a frame, up to 5 times 200 ms without progress, before it drops the connection.

## 4. Alternatives

- **Paged queue updates** would keep frames small, but need a new method and a way to abandon a half-sent queue.
- **A lower limit with fixed rows** needs about 2 KiB per track in each process: roughly 100 MB each at 50,000 tracks.
