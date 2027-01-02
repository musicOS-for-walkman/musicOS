# Third-party software and redistribution boundaries

This is an audit checklist, not a complete software bill of materials or legal clearance for any particular build. musicOS does not publish an official installer or ready-to-flash firmware bundle.

| Component | License and distribution considerations |
| --- | --- |
| LVGL | MIT; statically linked into the native UI. Preserve notices. |
| FFmpeg | LGPL-2.1+ audio-only build in the default defconfig: GPL, nonfree, all encoders/muxers, video codecs, and Dolby/DTS decoders are disabled, keeping only the audio demuxers/decoders/parsers needed by the player. Verify the actual build and LGPL relinking/source requirements as applicable. |
| ALSA / BlueZ / BlueALSA | Separate upstream terms; `musicos-bluez-alsa` pins BlueALSA 4.3.1 (MIT) with SBC and LDAC enabled by default. FDK-AAC is disabled by default (`BR2_PACKAGE_MUSICOS_BLUEZ_ALSA_AAC=n`) and blocked in public CI builds. |
| FreeType / TagLib / libunistring / SQLite / SDL2 / SDL3 / JPEG | Separate upstream licenses and notices; audit the ARM, host and WASM artifacts separately. |
| Unicode UCD (Unihan) | Unicode-3.0; offline-generated CJK reading tables (`ui_sortname_pinyin.c`, `ui_sortname_jp.c`) built via `scripts/gen-cjk-sort-tables.py`. Preserve attribution notices. |
| OpenSSL 3 | Apache-2.0; used by the C AirPlay Sender. Check actual linked version and notices. |
| Open-vela Sony LDAC | Apache-2.0 with NOTICE (see pinned libldac package); review codec patent/trademark obligations separately. |
| Fraunhofer FDK AAC (opt-in only) | Special FDK license; **not** GPL-compatible (BlueALSA links GPL-2.0+ `libbluetooth`) and carries no patent grant. Disabled in default defconfig and rejected by CI compliance gates; if enabled locally for private use, do not redistribute the resulting binary or rootfs. |
| Wi-Fi / Bluetooth / networking | Sony/Linux-derived modules and patches retain applicable kernel terms; WPA supplicant, iw, Dropbear, Avahi and D-Bus retain their upstream terms. |
| Rust webd | Original code MIT; inspect Cargo.lock and licenses of actually linked crates (Tokio, Axum, Serde, getrandom, etc.). |
| Frontend SDK / wire / IPC specification | Original code and specification MIT; preserve notices in redistributions, including statically linked clients. Audit provenance and third-party material separately. |
| React webui | Original code MIT; inspect pnpm-lock.yaml and shipped React/React Router/Lucide and bundled assets, including generated/minified JS. |
| Future AirPlay Receiver | Shairport Sync/nqptp and any other actual dependencies require separate review when introduced; this is not a grant or assertion of current inclusion. |
| Sony/MediaTek binary firmware, boot images, Mali/EGL/GLES, proprietary board modules, calibration data | No redistribution rights granted by musicOS; inspect actual rootfs and boot artifacts rather than assuming all runtime assets are absent. |
| Fonts, screenshots, album art, AirPlay glyph and other assets | Audit source, copyright, license and trademark/design rights individually; the player grant does not relicense third-party material. |
| Buildroot and kernel | Each distributed package, patch and source tree retains its own licensing and corresponding-source obligations. |

## Third-party distributions

- **Modified/commercial binaries:** GPLv3 permits charging for copies and distributing modified works. Comply with applicable GPL terms, including Corresponding Source (including required build/install scripts) and, where GPLv3 section 6 requires it, Installation Information. See the [limited Sony graphics linking exception](player/LICENSE-EXCEPTION.md).
- **Independent installers:** permitted under applicable licenses. An installer does not automatically become GPL-covered merely by installing GPL software; copied/linked code and corresponding-source obligations must be reviewed. Prefer obtaining necessary proprietary assets from the recipient's own device rather than embedding them, but extraction does not itself establish legal permission.
- **Independent IPC clients:** the MIT SDK and wire archives may be linked into independent proprietary or open-source clients, subject to MIT notices and any applicable third-party terms. Original protocol documentation and embedded examples are MIT as well. This does not relicense GPL-covered daemon or frontend code.
- **Rootfs/flash images:** identify every shipped component and asset. A GPLv3 player does not authorize redistribution of Sony originals or waive other packages' terms.
- **Codecs, DSP, network audio:** copyright permission is distinct from third-party patent, trademark and other rights. Third-party distributions are not endorsed or warranted by musicOS.

Before distributing binaries or rootfs, run Buildroot `make legal-info`, review its warnings and compare its output with actual contents. Both first-party packages build directly from the Git worktree with empty SOURCE/SITE; Buildroot may skip them when collecting legal-info. Archive the exact source revision, applicable license texts/notices, build/install scripts, dependency sources and lockfiles separately. The tool does not certify compliance. Include MIT notices for the SDK, wire, webd and Web UI in shipped artifacts as applicable, and review third-party assets and dependencies in the bundled Web UI before distribution.

References: [GPLv3](https://www.gnu.org/licenses/gpl-3.0.html), [GPL FAQ](https://www.gnu.org/licenses/gpl-faq.html#GPLIncompatibleLibs), [FFmpeg legal](https://ffmpeg.org/legal.html), [Buildroot legal-info](https://buildroot.org/downloads/manual/manual.html#legal-info).

Sony, Walkman, Apple and AirPlay names and marks belong to their respective owners. musicOS is not affiliated with or endorsed by them.
