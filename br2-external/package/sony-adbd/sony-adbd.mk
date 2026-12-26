################################################################################
#
# sony-adbd — stock adbd for development/debug only
#
################################################################################

# NOTE: do not name this SONY_ADBD_DIR: Buildroot reserves <PKG>_DIR for the
# package build directory and silently overwrites it.
SONY_ADBD_SRC_RAW = $(call qstrip,$(BR2_PACKAGE_SONY_ADBD_DIR))

ifeq ($(filter /%,$(SONY_ADBD_SRC_RAW)),)
SONY_ADBD_SRC = $(BR2_EXTERNAL_MUSICOS_PATH)/$(SONY_ADBD_SRC_RAW)
else
SONY_ADBD_SRC = $(SONY_ADBD_SRC_RAW)
endif

SONY_ADBD_LICENSE = Proprietary
SONY_ADBD_REDISTRIBUTE = NO
SONY_ADBD_SITE = $(SONY_ADBD_SRC)
SONY_ADBD_SITE_METHOD = local

define SONY_ADBD_INSTALL_TARGET_CMDS
	if [ ! -f $(@D)/adbd ]; then \
		echo "sony-adbd: $(SONY_ADBD_SRC) does not contain adbd" >&2; \
		exit 1; \
	fi
	$(INSTALL) -D -m 0755 $(@D)/adbd $(TARGET_DIR)/usr/sbin/adbd
	mkdir -p $(TARGET_DIR)/usr/lib
	for lib in $(@D)/*.so $(@D)/*.so.*; do \
		[ -e "$$lib" ] || continue; \
		$(INSTALL) -m 0644 "$$lib" $(TARGET_DIR)/usr/lib/; \
	done
endef

$(eval $(generic-package))
