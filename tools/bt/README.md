# tools/bt — HW-04i POC helpers

`wmt_setup.c` configures the MediaTek WMT/STP BT HIF before the stock patch
launcher and `hci_stp.ko` run.  It only talks to `/dev/stpwmtA`; it does not
touch NVRAM or Sony `/data`.

Cross-build the rootfs helpers (`wmt_setup` and clean-room `6620_launcherA` shims):

```sh
make -C tools/bt CROSS_COMPILE=../../out/musicos/host/bin/arm-buildroot-linux-gnueabihf- wmt_setup wmt-shim
```

`wmt_setup [patch-dir]` defaults to `/system/etc/firmware/` and is installed to
`/usr/bin/wmt_setup` by `post-build.sh`.

`wmt-shim` builds minimal MIT-licensed shared library stubs (`shim/libcutils.so`,
`shim/libglibc_bridge.so`, `shim/libcxxrt.so.1`, `shim/libc++.so.1`) installed
into `/usr/lib/musicos/wmt-shim/`. `S34wmt` runs Sony's stock
`/system/bin/6620_launcherA` directly from read-only `/system` (p19) under
Buildroot's glibc with `LD_LIBRARY_PATH=/usr/lib/musicos/wmt-shim`, eliminating
the need to copy Sony's ramdisk glibc 2.23 libraries onto `/opt3`.

`btctl` is the GDBus control prototype for the player BT backend (ADR-0023):
`status`, `scan [sec]`, `pair ADDR`, `connect ADDR`, `disconnect ADDR`.  It
registers a NoInputNoOutput `org.bluez.Agent1` for pairing; the player will use
the same D-Bus operations from a worker (not this CLI).  Cross-build it with
GIO pkg-config:

```sh
SYSROOT=../../out/musicos/host/arm-buildroot-linux-gnueabihf/sysroot
PKG_CONFIG_SYSROOT_DIR=$SYSROOT \
PKG_CONFIG_LIBDIR=$SYSROOT/usr/lib/pkgconfig:$SYSROOT/usr/share/pkgconfig \
make -C tools/bt CROSS_COMPILE=../../out/musicos/host/bin/arm-buildroot-linux-gnueabihf- btctl
```

`btctl` is not installed into the rootfs yet; push it to `/tmp` for testing.
Do not use it as the final player backend (see ADR-0023).

For the POC runtime staging (modules, stock launcher, Sony glibc 2.23 libs),
see [`scripts/bt/stage-device.sh`](../../scripts/bt/stage-device.sh).  Those
blobs stay on the device, not in git.  Productization still needs the minimal
open WMT launcher and a packaged `hci_stp.ko`/`bluetooth.ko`.
