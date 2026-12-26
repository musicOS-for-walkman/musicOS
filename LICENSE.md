# musicOS licensing scope

musicOS uses component-specific licenses, not a blanket license for every file in this repository. The grants below cover only material its copyright holders are entitled to license. Existing third-party copyright, license and attribution notices take precedence for their respective material.

| Component | Terms |
| --- | --- |
| Original musicOS-authored source, tests and build files under `player/`, except the MIT subtrees below (daemon, LVGL and reference frontends, CLI, launcher, host/WASM harness and C AirPlay Sender) | **GPL-3.0-or-later**, with a limited Sony graphics linking permission; see [player license](player/LICENSE.md), [GPLv3 text](player/COPYING), [exception](player/LICENSE-EXCEPTION.md) |
| Original Frontend SDK in `player/sdk/` (libmusicos_frontend.a) | **MIT**; [license](player/sdk/LICENSE) |
| Original common wire layer in `player/shared/wire/` (libmusicos_wire.a) | **MIT**; [license](player/shared/wire/LICENSE) |
| Original [frontend IPC protocol specification and embedded examples](docs/frontend-protocol.md) | **MIT**; [license text](LICENSES/MIT.txt) |
| Original shared `panel_geometry.h` (and `player/platform/` display/input layer shared with `bootui`) | GPL-3.0-or-later; same limited additional permission |
| Original Rust daemon code in `webd/` | **MIT**, as already declared in [Cargo.toml](webd/Cargo.toml); see [webd/LICENSE](webd/LICENSE) |
| Original React management client in `webui/` | **MIT**; [license](webui/LICENSE). Dependencies and third-party assets retain their own terms. |
| `kernel/hci_stp/hci_stp.c` and `kernel/cxd3778gf_tone_apply/cxd3778gf_tone_apply.c` | Existing GPL-2.0-only declarations (legacy SPDX identifier GPL-2.0); [GPLv2 text](LICENSES/GPL-2.0-only.txt) |
| Sony/Linux-derived kernel files, touch drivers, CONSYS Wi-Fi and kernel patches | Preserve applicable original GPLv2 terms and upstream notices; verify provenance file by file. No GPLv3 relicensing. |
| Other bootui/initramfs, board configuration, documentation, scripts, fonts, artwork and tools | No new blanket license granted; preserve existing terms and audit before distribution |
| Buildroot packages, Rust crates and JS dependencies | Their respective upstream terms |
| Sony/MediaTek binaries, firmware, calibration, proprietary assets and trademarks | Not licensed for redistribution by musicOS |

Community members may modify, distribute and sell GPL-covered builds and make independent installers, subject to applicable licenses and corresponding-source obligations. No official installer or ready-to-flash firmware distribution is introduced by this policy. Third-party patent rights and proprietary-asset permissions are not granted by this project.

See [third-party notices and distribution guidance](THIRD_PARTY_NOTICES.md). musicOS is not affiliated with or endorsed by Sony or Apple.
