# tools/bt — HW-04i POC helpers

`wmt_setup.c` configures the MediaTek WMT/STP BT HIF before the stock patch
launcher and `hci_stp.ko` run.  It only talks to `/dev/stpwmtA`; it does not
touch NVRAM or Sony `/data`.

Cross-build (the output runs on the device):

```sh
make -C tools/bt CROSS_COMPILE=../../musicOS/out/musicos/host/bin/arm-buildroot-linux-gnueabihf-
```

`wmt_setup [patch-dir]` defaults to `/system/etc/firmware/`.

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
