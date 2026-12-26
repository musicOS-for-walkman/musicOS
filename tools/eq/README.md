# musicos-eq-stock

Small GPL-2.0 helper that restores the stock CXD3778GF "sg" tone table before
the player starts.

## Why

The Sony audio service is not part of musicOS.  After boot,
`/proc/icx_audio_cxd3778gf_data/tct_sg` can therefore be 320 zero bytes even
though the codec driver is loaded.  Applying that zero table is not a valid
flat response.  This tool reads the device's own
`/system/usr/share/audio_dac/tc_1290.tbl` (fallback `tc_1288.tbl`), extracts
slot 5, appends the driver checksum, writes `tct_sg`, and asks the GPL helper
module to apply it.

The Sony table stays on p19 `/system`; it is read at runtime and is not copied
into this repository or the rootfs.

## Build

```sh
cd musicOS/tools/eq
make
```

Output: `musicos-eq-stock` (ARMv7, built with the Buildroot toolchain).

## Use

```sh
musicos-eq-stock [--stock PATH] [--no-apply] [--quiet]
```

- `--stock PATH`: use a specific `tc_*.tbl`.
- `--no-apply`: only write `tct_sg`; useful if the helper module is absent.
- `--quiet`: only log errors.

Exit status is non-zero when no non-zero slot 5 could be read, the proc write
failed, or `--apply` was requested but `/proc/cxd3778gf_tone_apply` is missing.

## Boot integration

`br2-external/board/musicos/rootfs-overlay/etc/init.d/S89eq` runs before
`S90player`:

1. `insmod /usr/lib/musicos/cxd3778gf_tone_apply.ko`
2. `/usr/bin/musicos-eq-stock --stock /system/usr/share/audio_dac/tc_1290.tbl`
3. `EqBackend` later sees a non-zero stock table and the player footer shows
   `硬件 EQ 就绪`.

If the module or stock file is absent, the script logs the failure and boot
continues; EQ is simply unavailable.
