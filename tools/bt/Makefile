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

SHIM_DIR := shim
SHIM_LIBS := $(SHIM_DIR)/libcutils.so \
             $(SHIM_DIR)/libglibc_bridge.so \
             $(SHIM_DIR)/libcxxrt.so.1 \
             $(SHIM_DIR)/libc++.so.1

all: wmt_setup wmt-shim btctl

wmt_setup: wmt_setup.c
	$(CC) $(CFLAGS) -o $@ $<

wmt-shim: $(SHIM_LIBS)

$(SHIM_DIR)/libcutils.so: wmt_launcher_shim.c
	mkdir -p $(SHIM_DIR)
	$(CC) $(CFLAGS) -fPIC -shared -pthread -Wl,-soname,libcutils.so -o $@ $<

$(SHIM_DIR)/libglibc_bridge.so: empty_shim.c
	mkdir -p $(SHIM_DIR)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libglibc_bridge.so -o $@ $<

$(SHIM_DIR)/libcxxrt.so.1: empty_shim.c
	mkdir -p $(SHIM_DIR)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libcxxrt.so.1 -o $@ $<

$(SHIM_DIR)/libc++.so.1: empty_shim.c
	mkdir -p $(SHIM_DIR)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libc++.so.1 -o $@ $<

btctl: btctl.c
	$(CC) $(CFLAGS) $(GIO_CFLAGS) -o $@ $< $(GIO_LIBS)

clean:
	rm -rf wmt_setup btctl $(SHIM_DIR)

.PHONY: all wmt-shim clean
