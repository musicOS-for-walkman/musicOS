################################################################################
#
# mali-blob — closed-source Mali EGL/GLES userspace
#
################################################################################

# NOTE: do not name this MALI_BLOB_DIR: Buildroot reserves <PKG>_DIR for the
# package build directory and silently overwrites it.
MALI_BLOB_SRC_RAW = $(call qstrip,$(BR2_PACKAGE_MALI_BLOB_DIR))

ifeq ($(filter /%,$(MALI_BLOB_SRC_RAW)),)
MALI_BLOB_SRC = $(BR2_EXTERNAL_MUSICOS_PATH)/$(MALI_BLOB_SRC_RAW)
else
MALI_BLOB_SRC = $(MALI_BLOB_SRC_RAW)
endif

MALI_BLOB_LICENSE = Proprietary
MALI_BLOB_REDISTRIBUTE = NO
MALI_BLOB_SITE = $(MALI_BLOB_SRC)
MALI_BLOB_SITE_METHOD = local

define MALI_BLOB_INSTALL_TARGET_CMDS
	mkdir -p $(TARGET_DIR)/usr/lib
	if [ -f $(@D)/libMali_linux.so ]; then \
		cp -f $(@D)/libMali_linux.so $(TARGET_DIR)/usr/lib/libMali_linux.so; \
	elif [ -f $(@D)/libEGL.so ]; then \
		cp -f $(@D)/libEGL.so $(TARGET_DIR)/usr/lib/libMali_linux.so; \
	else \
		echo "mali-blob: no libMali_linux.so or libEGL.so in $(MALI_BLOB_SRC)" >&2; \
		exit 1; \
	fi
	ln -sf libMali_linux.so $(TARGET_DIR)/usr/lib/libEGL.so
	ln -sf libMali_linux.so $(TARGET_DIR)/usr/lib/libGLESv2.so
endef

$(eval $(generic-package))
