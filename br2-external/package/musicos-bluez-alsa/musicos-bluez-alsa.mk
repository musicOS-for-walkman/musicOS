################################################################################
#
# musicos-bluez-alsa — BlueALSA with AAC + LDAC source endpoints
#
################################################################################

MUSICOS_BLUEZ_ALSA_VERSION = 4.3.1
MUSICOS_BLUEZ_ALSA_SITE = $(call github,Arkq,bluez-alsa,v$(MUSICOS_BLUEZ_ALSA_VERSION))
MUSICOS_BLUEZ_ALSA_LICENSE = MIT
MUSICOS_BLUEZ_ALSA_LICENSE_FILES = LICENSE
MUSICOS_BLUEZ_ALSA_DEPENDENCIES = \
	alsa-lib bluez5_utils libglib2 sbc fdk-aac libldac host-pkgconf
MUSICOS_BLUEZ_ALSA_AUTORECONF = YES

MUSICOS_BLUEZ_ALSA_CONF_OPTS = \
	--enable-a2dpconf \
	--enable-aplay \
	--enable-cli \
	--disable-debug-time \
	--enable-aac \
	--enable-ldac \
	--disable-mp3lame \
	--disable-mpg123 \
	--disable-msbc \
	--disable-opus \
	--disable-hcitop \
	--disable-rfcomm \
	--disable-midi \
	--disable-systemd \
	--disable-ofono \
	--disable-upower \
	--disable-lc3-swb \
	--with-alsaplugindir=/usr/lib/alsa-lib \
	--with-alsaconfdir=/etc/alsa/conf.d

$(eval $(autotools-package))
