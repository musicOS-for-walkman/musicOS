# RFC-0005: Stock Sound Effects (Vinyl Processor and DSEE HX)

- **Status**: Draft (implemented; run on a ZX300A; not tested on a WM1A)
- **Date**: 2026-12-29
- **Scope**: `player/daemon/audio/`, `player/fx/`, `player/shared/wire/fx_proto.h`, `player/frontends/lvgl/settings/`

## 1. Context

The stock firmware offers Vinyl Processor and DSEE HX. Their code is in `/system/vendor/sony/lib/libSoundServiceFw.so` on the user's own stock partition. This adds both to Settings > Sound without shipping any Sony file.

## 2. Compliance boundary

- No stock binary, tuning file or excerpt of one is in this repository or an image. The library and its parameter files are opened on the device at run time.
- Block sizes, struct layouts, buffer sizes and call order were worked out by disassembling the stock library, then confirmed by running it on a ZX300A. The code in this repository was written from those findings; no disassembly is included.
- Without the stock files the effects are shown as unavailable and playback is unchanged.
- Maintainers should decide whether calling the stock library in this way fits the project before this is merged.

## 3. Why a helper process

The library needs the stock glibc 2.23 and cannot be loaded into `musicosd`. `musicos-fx` therefore runs under the stock loader, one process per effect. It also contains faults: if the library crashes, hangs or answers late, `musicosd` kills the helper and the music goes on unprocessed.

`musicosd` starts it with the libc copy in `/opt3/musicOS/data/bt/lib`, the one that Bluetooth support already uses. A player without that directory shows the effects as unavailable.

`make fx-dev` links the helper against generated stand-ins (`scripts/gen-stock-libc-stub.sh`), so a build needs no stock file.

## 4. Protocol

One `SOCK_SEQPACKET` message per request and per reply over an abstract socket. `shared/wire/fx_proto.h` is the contract: `HELLO`, `CONFIG` (type or mode, and rate), `RESET`, `PROCESS`. Audio is interleaved stereo float. The protocol is private to these two programs, which are always updated together, so it carries no version negotiation.

## 5. Place in the audio path

```text
decoder -> [DSEE HX, 44.1/48 -> 176.4/192 kHz] -> FIFO -> [Vinyl] -> output
```

- Only the headphone jacks are processed: not Bluetooth, AirPlay, the mix session or the calibration tone.
- With both effects off no sample is touched and no helper runs. Both are off by default.
- DSEE HX changes the output rate, so switching it reopens the current track at its position, with a short gap.

## 6. Cost and open points

Measured on a ZX300A with 44.1 kHz material, share of one core for all of playback: off 7.6 %, Vinyl 17.6 %, DSEE HX 29.7 %, both 51.5 %.

Not verified: effect on battery life, suspend and resume while an effect is on, and the WM1A.
