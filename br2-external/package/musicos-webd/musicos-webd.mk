################################################################################
#
# musicos-webd — independent Rust HTTP/REST + Web UI + MCP daemon (ADR-0103)
#
################################################################################
#
# Built directly from $(BR2_EXTERNAL_MUSICOS_PATH)/../webd using the host's
# `cargo` (target armv7-unknown-linux-gnueabihf) and linked with Buildroot's
# arm-buildroot-linux-gnueabihf-gcc wrapper so the binary matches the target's
# glibc 2.42 + Linux 3.10.26 compat ABI without rebuilding host-rustc.
#
MUSICOS_WEBD_VERSION = 0.1.0
MUSICOS_WEBD_SOURCE =
MUSICOS_WEBD_SITE =
MUSICOS_WEBD_LICENSE = MIT
# webd/LICENSE and webui/LICENSE cover original code, not third-party assets.
# SOURCE/SITE are empty; collect the exact worktree sources and dependency
# notices separately. REDISTRIBUTE is an archive-control flag, not an MIT
# restriction; dependency licenses and assets still need separate review (ADR-0104).
MUSICOS_WEBD_REDISTRIBUTE = NO

MUSICOS_WEBD_ROOT = $(BR2_EXTERNAL_MUSICOS_PATH)/../webd
MUSICOS_WEBUI_ROOT = $(BR2_EXTERNAL_MUSICOS_PATH)/../webui
MUSICOS_WEBD_TARGET = armv7-unknown-linux-gnueabihf

define MUSICOS_WEBD_BUILD_CMDS
	mkdir -p $(@D)/target
	CARGO_TARGET_DIR=$(@D)/target \
	CARGO_TARGET_ARMV7_UNKNOWN_LINUX_GNUEABIHF_LINKER=$(TARGET_CC) \
	RUSTFLAGS="-C target-cpu=cortex-a7" \
	cargo build --manifest-path $(MUSICOS_WEBD_ROOT)/Cargo.toml \
		--target $(MUSICOS_WEBD_TARGET) \
		--release --locked
	@if [ -d "$(MUSICOS_WEBUI_ROOT)/node_modules" ]; then \
		pnpm --dir $(MUSICOS_WEBUI_ROOT) run build; \
	elif [ ! -f "$(MUSICOS_WEBUI_ROOT)/dist/index.html" ]; then \
		echo "musicos-webd: webui/dist missing and node_modules not installed; falling back to minimal built-in HTML"; \
	fi
endef

define MUSICOS_WEBD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 \
		$(@D)/target/$(MUSICOS_WEBD_TARGET)/release/musicos-webd \
		$(TARGET_DIR)/usr/bin/musicos-webd
	@if [ -f "$(MUSICOS_WEBUI_ROOT)/dist/index.html" ]; then \
		rm -rf $(TARGET_DIR)/usr/share/musicos/web; \
		mkdir -p $(TARGET_DIR)/usr/share/musicos/web; \
		cp -r $(MUSICOS_WEBUI_ROOT)/dist/. $(TARGET_DIR)/usr/share/musicos/web/; \
		find $(TARGET_DIR)/usr/share/musicos/web -type f \( -name '*.html' -o -name '*.js' -o -name '*.css' -o -name '*.svg' \) -exec gzip -9 -k -f {} +; \
		chmod -R a+rX $(TARGET_DIR)/usr/share/musicos/web; \
	fi
endef

$(eval $(generic-package))
