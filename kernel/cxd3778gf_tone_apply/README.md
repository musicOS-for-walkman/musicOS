# cxd3778gf_tone_apply

GPL-2.0 helper module for the Sony NW-ZX300A CXD3778GF tone RAM.

## What it does

The stock SONY codec driver updates `cxd3778gf_tone_control_table[]` from
`/proc/icx_audio_cxd3778gf_data/tct_sg`, but its automatic
`adjust_tone_control()` only pushes the table to the codec on `TYPE_A`.
On the ZX300A (`TYPE_Z`) the table stays in driver memory.

This module creates `/proc/cxd3778gf_tone_apply` and exposes the missing
"push table to tone RAM" step:

```sh
# infer the table from the current output/headphone state
echo apply > /proc/cxd3778gf_tone_apply

# force table 5 (tct_sg / general S-Master headphone)
echo apply 5 > /proc/cxd3778gf_tone_apply
echo table 5 > /proc/cxd3778gf_tone_apply

cat /proc/cxd3778gf_tone_apply
```

`insmod` itself only resolves symbols and creates the proc file; it does not
touch the codec. The command is what runs the halt/write/restore sequence.

## Provenance and license

This is an independent GPL-2.0 implementation written from the Sony GPLv2
kernel sources shipped for this device:

- `sound/soc/codecs/cxd3778gf/cxd3778gf_control.c`
  - `adjust_tone_control()`
  - `cxd3778gf_register_modify()/write()/write_multiple()`
- `sound/soc/codecs/cxd3778gf/cxd3778gf_table.c`
  - `cxd3778gf_tone_control_table[]`
- `sound/soc/codecs/cxd3778gf/cxd3778gf_common.h`
- `sound/soc/codecs/cxd3778gf/cxd3778gf_table.h`
- `include/sound/cxd3778gf.h`

No code or comments are copied from the CC BY-NC-SA
`walkman-tuning-guide` helper. This module is GPL-2.0; do not relicense it
under a non-commercial license, and do not add the upstream CC module to this
repository.

The kernel symbols `present`, `cxd3778gf_tone_control_table` and the register
helpers are resolved with `kallsyms_lookup_name()`, so the target kernel needs
`CONFIG_KALLSYMS_ALL=y` (the stock 3.10.26 config has it).

## Build

The module is out-of-tree and is not a Buildroot package. Point it at a
prepared 3.10.26 kernel build tree and the ARM cross compiler:

```sh
cd musicOS/kernel/cxd3778gf_tone_apply
make -C /path/to/kbuild M="$PWD" ARCH=arm \
  CROSS_COMPILE=/path/to/arm-buildroot-linux-gnueabihf- \
  modules
```

Expected: `cxd3778gf_tone_apply.ko`, vermagic
`3.10.26 SMP preempt mod_unload ARMv7`, license `GPL`.

## Device test

```sh
adb push cxd3778gf_tone_apply.ko /tmp/
adb shell 'insmod /tmp/cxd3778gf_tone_apply.ko'
adb shell 'cat /proc/cxd3778gf_tone_apply'
adb shell 'dmesg | tail -20'
```

Before applying a custom table, read and save the current table:

```sh
adb shell 'cat /proc/icx_audio_cxd3778gf_data/tct_sg' > stock_sg.bin
```

Then write the table and trigger apply only while audio is paused/faded:

```sh
adb shell 'cat /tmp/tct_sg.bin > /proc/icx_audio_cxd3778gf_data/tct_sg'
adb shell 'echo apply 5 > /proc/cxd3778gf_tone_apply'
adb shell 'cat /proc/cxd3778gf_tone_apply'
```

Unload with `rmmod cxd3778gf_tone_apply`. 2026-11-01: loaded on a ZX300A
(slot b), `ready=1`, 25 apply operations while paused, no WDT/panic. Playback-
time apply, listening and cold-boot persistence are still unverified.
