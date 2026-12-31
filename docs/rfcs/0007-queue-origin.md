# RFC-0007: Reading Back Where the Queue Was Started

- **Status**: Draft (implemented; an earlier build with the same design runs on an NW-ZX300A, not verified on an NW-WM1A)
- **Date**: 2026-12-30
- **Scope**: `player/daemon/core/`, `player/daemon/rpc/`, `player/sdk/` (MIT), `player/frontends/lvgl/`, `docs/frontend-protocol.md`

## 1. Context

`queue.set` already carries an `origin`: the album, artist, folder or playlist page the queue was started from. The daemon keeps it and saves most of it, but a snapshot returns only `kind` and `arg`, and the SDK does not expose it at all.

The touch UI therefore keeps its own copy in memory for the arrow on the queue page. After a restart the copy is empty and the arrow is hidden until another track is picked.

## 2. Wire change

`queue.origin` in `state.snapshot` and `queue.changed` gains `arg2`, `scroll_y`, `parent_scroll_y` and `trail`. `queue.set` reads `parent_scroll_y`, which the SDK already sent and the daemon ignored, and the new optional `trail`. The saved session keeps all of them.

`trail` holds up to 255 bytes, without line breaks, that belong to the frontend. The touch UI stores the scroll offset of every page above the queue's page, root first (`0,340`). The daemon does not interpret it, so a frontend with different pages can store something else.

All fields are additions. `RPC_PROTOCOL_VERSION` stays 2, and sessions saved by an older version load with zero offsets and an empty `trail`.

## 3. SDK change

- `MfQueueView` gains `MfQueueOrigin origin`.
- `MfQueueOrigin` gains `trail`, before `focus`, and moves from `mf_commands.h` to `mf_types.h`, which `mf_commands.h` includes.

Code that names the fields compiles as before. A frontend has to be rebuilt against the new headers, because both structs grow.

## 4. Alternatives

- **Keep the copy in the frontend** and save it as a frontend preference: no protocol change, but it can disagree with the queue, which another client may replace.
- **A list of pages instead of `trail`**: readable by every client, but it would fix the touch UI's page types in the protocol.
