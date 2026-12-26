# Cross-build the HW-04i helpers.  Override CROSS_COMPILE with the Buildroot
# toolchain prefix.  btctl needs gio-2.0; cross pkg-config needs the sysroot:
#   SYSROOT=out/musicos/host/arm-buildroot-linux-gnueabihf/sysroot
#   PKG_CONFIG_SYSROOT_DIR=$SYSROOT \
#   PKG_CONFIG_LIBDIR=$SYSROOT/usr/lib/pkgconfig:$SYSROOT/usr/share/pkgconfig \
#   make -C tools/bt CROSS_COMPILE=.../arm-buildroot-linux-gnueabihf-
CC := $(CROSS_COMPILE)gcc
CFLAGS ?= -O2 -Wall -Wextra
PKG_CONFIG ?= pkg-config
GIO_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags gio-2.0)
GIO_LIBS ?= $(shell $(PKG_CONFIG) --libs gio-2.0)

all: wmt_setup btctl

wmt_setup: wmt_setup.c
	$(CC) $(CFLAGS) -o $@ $<

btctl: btctl.c
	$(CC) $(CFLAGS) $(GIO_CFLAGS) -o $@ $< $(GIO_LIBS)

clean:
	rm -f wmt_setup btctl

.PHONY: all clean
