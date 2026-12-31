################################################################################
#
# musicos-player — the native player UI/audio engine
#
################################################################################
#
# There is no packaged source: the player is built straight out of the work
# tree with its own Makefile, against this Buildroot output tree's staging
# libraries.  Copying the tree (SITE_METHOD=local) would drag third_party/lvgl
# and the developer's build* directories through Buildroot's rsync on every
# rebuild, which is both slow and wrong — those objects were built for another
# compiler.  An empty SOURCE/SITE keeps the download/extract steps no-ops and
# BUILD_CMDS owns the build directory.
#
#   make musicos-player-rebuild   # incremental, then reinstalls into target/
#
MUSICOS_PLAYER_VERSION = 0.1
MUSICOS_PLAYER_SOURCE =
MUSICOS_PLAYER_SITE =
MUSICOS_PLAYER_LICENSE = GPL-3.0-or-later, MIT
# sdk/ and shared/wire/ are MIT; the remaining original player is GPLv3+.
# Limited Sony EGL/GLES permission: player/LICENSE-EXCEPTION.md.
# SOURCE/SITE are intentionally empty for the worktree build; legal-info
# may skip this package. Archive player/COPYING, LICENSE.md, LICENSE-EXCEPTION.md
# plus player/sdk/LICENSE, player/shared/wire/LICENSE and exact
# corresponding source separately (see ADR-0104).

MUSICOS_PLAYER_DEPENDENCIES = ffmpeg alsa-lib jpeg sqlite taglib \
	libunistring libglib2 freetype openssl

# The work tree is one level above br2-external/.
MUSICOS_PLAYER_ROOT = $(BR2_EXTERNAL_MUSICOS_PATH)/..
# Both device trees call this package; the panel profile comes from the
# environment the build was started with (scripts/buildroot.sh exports it).
MUSICOS_PLAYER_DEVICE = $(or $(MUSICOS_DEVICE),zx300a)

# OUT_ROOT points at the Buildroot output tree (BASE_DIR) so the player's
# cross compiler, staging headers and EGL/GLES link stubs all come from the
# same tree that builds the rootfs.  BUILD stays inside $(@D) so the source
# directory is never polluted by Buildroot artifacts.
# The split stack (ADR-0098 Phase 2 / ADR-0100 Phase 4) builds the headless
# daemon, frontend supervisor, LVGL shell and debug CLI from the same tree.
# The legacy single-process `musicos-player` binary is no longer built or
# installed.  Targets are independent so a tree that only needs one can still
# build it.
define MUSICOS_PLAYER_BUILD_CMDS
	mkdir -p $(@D)
	$(MAKE) -C $(MUSICOS_PLAYER_ROOT)/player \
		OUT_ROOT=$(BASE_DIR) \
		DEVICE=$(MUSICOS_PLAYER_DEVICE) \
		BUILD=$(@D)/build-$(MUSICOS_PLAYER_DEVICE) \
		daemon airplayd-dev dsp-reverb-dev launcher-dev shell-dev ui-classic-dev ctl-dev
endef

define MUSICOS_PLAYER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicosd \
		$(TARGET_DIR)/usr/bin/musicosd
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicos-airplayd \
		$(TARGET_DIR)/usr/bin/musicos-airplayd
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicos-dsp-reverb \
		$(TARGET_DIR)/usr/bin/musicos-dsp-reverb
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicos-launcher.arm \
		$(TARGET_DIR)/usr/bin/musicos-launcher
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicos-shell.arm \
		$(TARGET_DIR)/usr/bin/musicos-shell
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicos-ui-classic.arm \
		$(TARGET_DIR)/usr/bin/musicos-ui-classic
	# S96musicosd-watchdog pings the control socket with this binary.
	$(INSTALL) -D -m 0755 $(@D)/build-$(MUSICOS_PLAYER_DEVICE)/musicos-ctl.arm \
		$(TARGET_DIR)/usr/bin/musicos-ctl
endef

$(eval $(generic-package))
