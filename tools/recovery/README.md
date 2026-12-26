# recovery tools

`backup.sh` / `restore.sh` / `verify.sh` copied from the workspace-level
firmware tooling (2026-10-25).

## When to use

- Run these **from stock Sony OS** (or the initramfs Sony handoff) with root
  adb. They read Sony properties (`ro.model.number`, `ro.sony.version`,
  `ro.serialno`), which a plain musicOS rootfs adbd does not provide.
- `backup.sh` dumps p1..p28, the two eMMC boot partitions, and the disk head.
  It does **not** modify the device.
- `restore.sh` writes back selected partition images over adb; it refuses to
  run unless model/serial match the backup manifest.
- `verify.sh` re-checks a backup directory against `manifest.json` using the
  host's `python3` (no device needed).

## Usage

```sh
# from musicOS/tools/recovery
./backup.sh                    # firmware partitions + boot0/1 + disk head
./backup.sh --with-contents    # also copy /contents
OUT=/path/to/backup ./backup.sh

./restore.sh <backup-dir> list
./restore.sh <backup-dir> bootimg recovery
NO_REBOOT=1 ./restore.sh <backup-dir> all

./verify.sh <backup-dir>
```

Default backup output is `musicOS/tools/recovery/../../../backup/<timestamp>`,
i.e. the workspace-level `backup/` directory. Override with `OUT=`.

## wipe-factory.sh

One-shot factory wipe for NW-ZX300A, run from the p8 initramfs (the caller
stages the official 2.02 boot image at the start of p20 first). It reinstalls
p8, reformats p20/p23/p24/p28 with Sony's `make_ext4fs`, runs
`format_contents` for p29 and drops the Walkman One leftovers from `/opt2`.
The script `mknod`s the block nodes it needs itself, so its device list must
match the partitions it touches.

## make-flashable.py

Builds `firmware_area.img` (sectors 0 .. p29 start) from a backup directory and
writes `restore/restore-firmware-area.sh` + `restore/restore-partition.sh`
(preloader/`flash_tool` commands), then records the image md5 in `manifest.json`.

```sh
python3 make-flashable.py <backup-dir> --skeleton <old-firmware_area.img>
```

`--skeleton` is not optional in practice on ZX300A: the EBR chain of the extended
partitions lives in the gaps between partition images (0x400000 / 0x480000), so a
plain concatenation of `parts/` leaves them zeroed and the kernel will not see
p26–p29.  Pass any older `firmware_area.img` of the same layout; every p1..p28
region is then overwritten by the fresh dump while the gaps are kept.  The
image is truncated back to `area_end` after the writes, so a skeleton from a
different layout cannot leave it longer than the `manifest.json` length or the
flash tool's `-l` argument.

## Important

- Partition images are not committed. Keep them outside git.
- `restore.sh` skips `android`, `contents`, `usrdata`, `cache`, `var`, `db`
  for `all`; write `android` explicitly or use the preloader route.
- For a device that cannot boot/adb at all, use the MediaTek preloader
  instructions in the workspace `README.md` / `backup/README.md` and
  `tools/flash_tool`; these scripts are not a brick recovery tool.
- The scripts are unchanged from the workspace originals except the default
  `OUT` path in `backup.sh`.
