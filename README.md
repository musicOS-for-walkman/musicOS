# musicOS

An open-source Linux userland and native audio player OS for **Sony NW-ZX300A** (480×800) and **NW-WM1A** (480×854) Walkman players.

<p align="center">
  <picture>
    <source srcset="https://media.musicos.ntzyz.io/DSC03657/musicos-walkman-hero-16x9.webp" type="image/webp" />
    <img src="https://media.musicos.ntzyz.io/DSC03657/musicos-walkman-hero-16x9.jpg" alt="Sony NW-WM1A (left) and NW-ZX300A (right) running musicOS" />
  </picture>
</p>

> [!WARNING]
> **Active development**: musicOS is still under heavy development. Expect bugs, unfinished features, and frequent breaking changes to IPC/RPC protocols, C SDK APIs, Web/MCP endpoints, and configuration formats. Always back up your device before flashing.

- **Full Documentation & User Guide**: **https://musicos.ntzyz.io** ([简体中文](https://musicos.ntzyz.io/zh/))
  - [First Installation](https://musicos.ntzyz.io/guide/first-installation) · [Device Support Matrix](https://musicos.ntzyz.io/overview/device-support) · [Backup & Recovery](https://musicos.ntzyz.io/backup-recovery/backup) · [Architecture & Custom UI](https://musicos.ntzyz.io/musicos/architecture-ipc)
- **Control-Plane Protocol Specification (MIT)**: [docs/frontend-protocol.md](docs/frontend-protocol.md)

## Overview

musicOS reuses Sony's GPL Linux 3.10.26 kernel and stock hardware drivers loaded read-only from `/system` at runtime, replacing Sony's userland stack with a lightweight, reproducible Linux system:

- **Non-invasive dual boot**: `p8` initramfs with `bootui` menu (`Slot-A` / `Slot-B` / `Sony Walkman` / `Boot log` / `UMS mode` / `Shutdown`), WDT rescue guard, and standalone USB Mass Storage. Never modifies `boot0`, `p7`, `p19`, or `p28`.
- **Read-only A/B rootfs**: Buildroot 2026.02.3 LTS + glibc on `p27` (`/opt3/musicOS/`), with persistent configuration and databases isolated from `/contents`.
- **Split audio daemon & hot-swappable frontends**:
  - `musicosd`: native PCM output (44.1–192 kHz, S16/S24/S32, gapless), 3.5 mm SE / 4.4 mm BTL jack detection, BS.1770 loudness normalization, hardware 5-band PEQ (CXD3778GF tone RAM), SQLite/TagLib library, and NDJSON JSON-RPC v2 over `/run/musicos/core.sock`.
  - `musicos-shell`: full-featured LVGL 9.6 + GLES2 60 fps UI.
  - `musicos-ui-classic`: lightweight zero-LVGL Click Wheel frontend with 3D Cover Flow, hot-swappable without interrupting playback.
  - `libmusicos_frontend.a` + `libmusicos_wire.a` (MIT): standalone C99 SDK for third-party frontends.
- **Connectivity**: UAC2 USB DAC (with dual-source mixing), bidirectional Bluetooth (BlueZ + BlueALSA with SBC/AAC/LDAC), onboard 2.4 GHz CONSYS Wi-Fi, Dropbear public-key SSH, pure-C AirPlay 2 Sender (`musicos-airplayd`), and Rust `musicos-webd` (React Web UI + REST API + `/mcp`).

## Repository Layout

```text
musicOS/
├── initramfs/       # p8 dual-boot initramfs builder and /boot.sh selector
├── bootui/          # EGL/fbdev boot menu and standalone UMS console
├── br2-external/    # Buildroot external tree (musicos_defconfig, overlay, packages)
├── kernel/          # Out-of-tree GPLv2 modules & patches (hci_stp, cxd3778gf_tone_apply, touch60, wifi)
├── player/          # Native C audio daemon (musicosd), AirPlay sender, MIT SDK/wire, platform layer, frontends & tests
├── webd/            # Unprivileged Rust HTTP/REST + MCP daemon (MIT)
├── webui/           # React management web client (MIT)
├── scripts/         # Buildroot, initramfs, EGL stub, slot-flashing, log collection & lint scripts
├── tools/           # Recovery scripts (backup/restore/verify) and BT/EQ helpers
└── docs/
    └── frontend-protocol.md  # Authoritative IPC protocol v2 spec (verified by arch-check.py)
```

## Quick Build

See the [Build & Install Guide](https://musicos.ntzyz.io/musicos/install) for full prerequisites and flashing instructions.

```sh
# 1. Build Buildroot A/B rootfs (fetches Buildroot 2026.02.3 & LVGL 9.6 on first run)
make -C tools/eq
./scripts/buildroot.sh        # NW-ZX300A (480x800) -> out/musicos/images/
./scripts/buildroot.sh wm1a   # NW-WM1A   (480x854) -> out/musicos-wm1a/images/

# 2. Build p8 initramfs (extracts stock kernel/ramdisk from your own device backup)
./scripts/fetch-device-assets.sh --p8 /path/to/backup/parts/bootimg.img
. .tmp/device-assets/env.sh
./initramfs/build.sh

# 3. Desktop simulator & architectural guardrails
make -C player host
make -C player lint
```

## Licensing & Disclaimers

musicOS uses component-specific licenses (GPL-3.0-or-later with Sony EGL linking exception for core player/platform code, MIT for the Frontend SDK, wire layer, protocol spec, `webd`, and `webui`, and GPL-2.0-only for kernel modules). No Sony or MediaTek proprietary binaries are distributed in this repository.

See [LICENSE.md](LICENSE.md) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for details. Sony, Walkman, Apple, and AirPlay are trademarks of their respective owners; this project is not affiliated with or endorsed by Sony or Apple.
