################################################################################
#
# libldac — Sony LDAC encoder + decoder + ABR
#
# The AOSP libldac tree (platform/external/libldac) is encoder-only at HEAD.
# open-vela carries Sony's later update which adds the decoder (commit
# 16e0fab, "update ldac source code ... provided by Sony Ltd").  BlueALSA
# needs ldacBT-dec to register an A2DP sink endpoint; pin the open-vela
# history so both directions come from one library and one handle layout.
#
################################################################################

LIBLDAC_VERSION = 6e0474c954103ff7aefb7908b97e65522c9208fa
LIBLDAC_SITE = https://github.com/open-vela/external_libldac.git
LIBLDAC_SITE_METHOD = git
LIBLDAC_LICENSE = Apache-2.0
LIBLDAC_LICENSE_FILES = LICENSE NOTICE
LIBLDAC_INSTALL_STAGING = YES

LIBLDAC_CFLAGS = $(TARGET_CFLAGS) -O3 -fPIC -I$(@D)/inc -I$(@D)/src

define LIBLDAC_BUILD_CMDS
	$(TARGET_CC) $(LIBLDAC_CFLAGS) -c $(@D)/src/ldaclib.c -o $(@D)/ldaclib.o
	$(TARGET_CC) $(LIBLDAC_CFLAGS) -c $(@D)/src/ldacBT.c -o $(@D)/ldacBT.o
	$(TARGET_CC) $(TARGET_LDFLAGS) -shared -Wl,-soname,libldacBT.so.2 \
		-o $(@D)/libldacBT.so.2.0.72 \
		$(@D)/ldacBT.o $(@D)/ldaclib.o -lm
	ln -sf libldacBT.so.2.0.72 $(@D)/libldacBT.so
	$(TARGET_CC) $(TARGET_CFLAGS) -O3 -fPIC -I$(@D)/abr/inc -I$(@D)/inc \
		-c $(@D)/abr/src/ldacBT_abr.c -o $(@D)/ldacBT_abr.o
	$(TARGET_CC) $(TARGET_LDFLAGS) -shared -Wl,-soname,libldacBT_abr.so.2 \
		-o $(@D)/libldacBT_abr.so.2.0.72 $(@D)/ldacBT_abr.o \
		-L$(@D) -lldacBT
endef

define LIBLDAC_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/inc/ldacBT.h \
		$(STAGING_DIR)/usr/include/ldacBT.h
	$(INSTALL) -D -m 0644 $(@D)/abr/inc/ldacBT_abr.h \
		$(STAGING_DIR)/usr/include/ldacBT_abr.h
	$(INSTALL) -D -m 0755 $(@D)/libldacBT.so.2.0.72 \
		$(STAGING_DIR)/usr/lib/libldacBT.so.2.0.72
	ln -sf libldacBT.so.2.0.72 $(STAGING_DIR)/usr/lib/libldacBT.so.2
	ln -sf libldacBT.so.2.0.72 $(STAGING_DIR)/usr/lib/libldacBT.so
	$(INSTALL) -D -m 0755 $(@D)/libldacBT_abr.so.2.0.72 \
		$(STAGING_DIR)/usr/lib/libldacBT_abr.so.2.0.72
	ln -sf libldacBT_abr.so.2.0.72 $(STAGING_DIR)/usr/lib/libldacBT_abr.so.2
	ln -sf libldacBT_abr.so.2.0.72 $(STAGING_DIR)/usr/lib/libldacBT_abr.so
	$(INSTALL) -D -m 0644 $(LIBLDAC_PKGDIR)/ldacBT-enc.pc \
		$(STAGING_DIR)/usr/lib/pkgconfig/ldacBT-enc.pc
	$(INSTALL) -D -m 0644 $(LIBLDAC_PKGDIR)/ldacBT-dec.pc \
		$(STAGING_DIR)/usr/lib/pkgconfig/ldacBT-dec.pc
	$(INSTALL) -D -m 0644 $(LIBLDAC_PKGDIR)/ldacBT-abr.pc \
		$(STAGING_DIR)/usr/lib/pkgconfig/ldacBT-abr.pc
endef

define LIBLDAC_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/libldacBT.so.2.0.72 \
		$(TARGET_DIR)/usr/lib/libldacBT.so.2.0.72
	ln -sf libldacBT.so.2.0.72 $(TARGET_DIR)/usr/lib/libldacBT.so.2
	$(INSTALL) -D -m 0755 $(@D)/libldacBT_abr.so.2.0.72 \
		$(TARGET_DIR)/usr/lib/libldacBT_abr.so.2.0.72
	ln -sf libldacBT_abr.so.2.0.72 $(TARGET_DIR)/usr/lib/libldacBT_abr.so.2
endef

$(eval $(generic-package))
