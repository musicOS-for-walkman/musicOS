# Player licensing

Original musicOS-authored code, tests and build files in this directory are licensed under **GPL-3.0-or-later**, except for the MIT subtrees listed below and material governed by separate third-party terms. The GPL scope includes `musicosd`, `musicos-shell`, `musicos-launcher`, `musicos-ctl`, `musicos-airplayd` (C Sender), reference frontend and host/WASM harness code outside the MIT subtrees.

## Permissive SDK boundary

- [`sdk/` — MIT](sdk/LICENSE): frontend SDK (`libmusicos_frontend.a`), including public headers and implementation.
- [`shared/wire/` — MIT](shared/wire/LICENSE): shared protocol/data-plane utilities (`libmusicos_wire.a`).
- [Frontend protocol specification](../docs/frontend-protocol.md) and its original embedded examples: MIT.

These MIT grants take precedence over the player-wide GPL default for the specified original material. Both archives may be copied, modified, statically or dynamically linked, and distributed in open-source or proprietary applications under the MIT terms. Preserve the applicable notices. Combining them with GPL-covered core or UI code does not remove the GPL obligations for that combined work; independent clients do not become GPL-covered merely by communicating over IPC. Other `shared/` code, platform adapters and reference frontend code are not automatically MIT.

## GPL-covered player components

- [GNU GPL version 3](COPYING)
- [Limited additional permission for Sony Walkman EGL/GLES linking](LICENSE-EXCEPTION.md)
- [Repository component license map](../LICENSE.md)
- [Distribution and third-party obligations](../THIRD_PARTY_NOTICES.md)

The shared file `../panel_geometry.h` has the same GPL grant and exception; `player/platform/` (including the shared fbdev presenter used by `bootui`) is covered under `player/` above, and other `bootui/` files are not relicensed by this decision.

The graphics exception applies only where the relevant copyright holders can authorize it, and only to GPL-covered material. It does not grant rights to redistribute Sony libraries, firmware or other proprietary assets. Third-party code, fonts, icons, artwork and other material retain their applicable licenses.
