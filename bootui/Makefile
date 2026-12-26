# Cross-compile bootui for the initramfs, plus host-only preview/test targets.
# Usage: make EGL_LIBS=/path/to/egl/libs
CROSS_CC ?= zig cc -target arm-linux-gnueabihf.2.23
EGL_LIBS ?= ../../egl/libs
PANEL_H ?= 800
CFLAGS ?= -O3 -Wall -I. -I../player/platform/include
LDLIBS = -L$(EGL_LIBS) -lEGL -lGLESv2 -lm

PRESENT_SRCS = ../player/platform/device/present_fbdev.c \
               ../player/platform/device/present_fbdev_upload.c \
               ../player/platform/common/mp_log.c
PRESENT_HEADERS = ../player/platform/include/musicos_platform/present.h \
                  ../player/platform/include/musicos_platform/log.h \
                  ../player/platform/device/present_fbdev_gl.h \
                  ../player/platform/device/present_fbdev_internal.h

SOURCES = bootui.c $(PRESENT_SRCS) ums.c
HEADERS = $(PRESENT_HEADERS) ums.h font8x16.h ../panel_geometry.h

bootui: $(SOURCES) $(HEADERS) Makefile
	$(CROSS_CC) $(CFLAGS) -DMUSICOS_PANEL_H=$(PANEL_H) -o $@ $(SOURCES) $(LDLIBS)

# Host targets: `make test` exercises the UMS gadget sequence against a fake
# sysfs tree, `make dump` renders one view to a PPM for layout review.
HOST_CC ?= cc
HOST_CFLAGS ?= -O2 -Wall -Wextra -I. -I../player/platform/include

test: ums_test
	./ums_test

ums_test: ums_test.c ums.c ums.h
	$(HOST_CC) $(HOST_CFLAGS) -o $@ ums_test.c ums.c

dump: bootui-dump
bootui-dump: bootui.c ums.c present_stub.c $(HEADERS) Makefile
	$(HOST_CC) $(HOST_CFLAGS) -DBOOTUI_DUMP -DMUSICOS_PANEL_H=$(PANEL_H) \
		-o $@ bootui.c ums.c present_stub.c

clean:
	rm -f bootui bootui-dump ums_test

.PHONY: clean test dump
