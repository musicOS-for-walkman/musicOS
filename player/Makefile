# LVGL 9.6 frontend and headless daemon for NW-ZX300A / NW-WM1A (musicOS)
#
#   make fetch       download pinned LVGL into third_party/lvgl
#   make             build the split ARM stack (daemon, launcher, shell, ctl)
#   make DEVICE=wm1a build the 480x854 NW-WM1A layout
#   make host        build ./musicos-player-host (desktop in-process debug shell)
#   make wasm        build the browser shell (in-process daemon bridge)
#   make DEBUG=1     ARM build with the 2 s fps/timing report (not for rootfs)
#   make clean

# Panel profile.  The two devices share 480 px width and the 48 px status bar;
# only the height differs.  This is deliberately a build-time profile: there
# is no runtime resizing on either player.
DEVICE     ?= zx300a
ifeq ($(DEVICE),wm1a)
PANEL_H    ?= 854
else
PANEL_H    ?= 800
endif

# Buildroot writes the cross toolchain into the *device's* output tree, so a
# machine that only ever built `DEVICE=wm1a` has it under out/musicos-wm1a.
# Prefer the tree that exists; OUT_ROOT can still force a specific one.
OUT_ROOT   ?= $(if $(wildcard ../out/musicos-$(DEVICE)/host/bin),\
                 ../out/musicos-$(DEVICE),../out/musicos)
CROSS_CC   ?= $(OUT_ROOT)/host/bin/arm-buildroot-linux-gnueabihf-gcc
CROSS_CXX  ?= $(OUT_ROOT)/host/bin/arm-buildroot-linux-gnueabihf-g++
CROSS_AR   ?= $(OUT_ROOT)/host/bin/arm-buildroot-linux-gnueabihf-ar
CROSS_NM   ?= $(OUT_ROOT)/host/bin/arm-buildroot-linux-gnueabihf-nm
BUILD      ?= $(if $(filter wm1a,$(DEVICE)),build-wm1a,build)
LVGL_DIR   := third_party/lvgl
FT_DIR     ?= ../../third_party/freetype
# A clean Buildroot tree has no `staging` symlink until staging-finalize; the
# real sysroot is under host/.  Prefer whichever exists so package builds work
# before the symlink is created.
STAGING ?= $(if $(wildcard $(OUT_ROOT)/staging/usr/include),\
             $(OUT_ROOT)/staging,$(OUT_ROOT)/host/arm-buildroot-linux-gnueabihf/sysroot)
FT_STAGING ?= $(STAGING)/usr
# Link-only EGL/GLES stubs.  The real Mali userspace is loaded from the stock
# /system partition at runtime (S90player), never linked from the repository.
EGL_LINK_DIR ?= $(BUILD)/egl-stub
EGL_STUB_STAMP := $(EGL_LINK_DIR)/.stub
GLIB_INC   := -I$(STAGING)/usr/include/glib-2.0 \
              -I$(STAGING)/usr/lib/glib-2.0/include
PRESENT    := platform/device/present_fbdev.c platform/device/present_fbdev_upload.c
LVGL_STAMP := $(LVGL_DIR)/.fetched

# Prefer the Buildroot staging FreeType (same headers/libs as the rootfs).
# Fall back to the checked-in static library for builds without a staging tree.
ifeq ($(wildcard $(FT_STAGING)/lib/libfreetype.so),)
FT_CPPFLAGS := -I$(FT_DIR)/include
FT_LDLIBS   := $(FT_DIR)/lib/libfreetype.a
FT_DEP      := $(FT_DIR)/lib/libfreetype.a
else
FT_DIR      := $(FT_STAGING)
FT_CPPFLAGS := -I$(FT_DIR)/include/freetype2
FT_LDLIBS   := -L$(FT_DIR)/lib -lfreetype
FT_DEP      := $(FT_DIR)/lib/libfreetype.so
endif

# 64-bit file calls: with the 32-bit ones readdir() fails (EOVERFLOW) on exFAT
# folders whose entries have large inode numbers, and files over 2 GiB do not
# open.
CFLAGS  := -O3 -g0 -Wall -Wextra -Wno-unused-parameter -DMUSICOS_SHELL \
           -U_FILE_OFFSET_BITS -D_FILE_OFFSET_BITS=64 \
           -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard \
           -ffunction-sections -fdata-sections \
           -DLV_CONF_INCLUDE_SIMPLE -DMUSICOS_DEVICE -DMUSICOS_PANEL_H=$(PANEL_H) \
           -I. -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src \
           $(FT_CPPFLAGS) -Iplatform/include \
           -I$(STAGING)/usr/include $(GLIB_INC) -pthread
ifeq ($(DEBUG),1)
CFLAGS += -DMUSICOS_DEBUG
endif

# core/rpc_events.c and friends pick the panel/device name from these macros,
# so they must follow DEVICE; the old build only defined MUSICOS_DEVICE and
# every device reported "host"/800 (2026-12-03 fix review).
ifeq ($(DEVICE),wm1a)
CFLAGS += -DMUSICOS_DEVICE_WM1A
else
CFLAGS += -DMUSICOS_DEVICE_ZX300A
endif


LDFLAGS := -Wl,--gc-sections -s

# BUILD is relative for the normal developer build and absolute for the
# Buildroot package ($(@D)/build-<device>); prefixing CURDIR unconditionally
# created a mirror of the absolute path inside player/ (RFS-13 gate).
ZIG_TMP   := $(if $(filter /%,$(BUILD)),$(BUILD)/tmp,$(CURDIR)/$(BUILD)/tmp)
ZIG_CACHE := $(if $(filter /%,$(BUILD)),$(BUILD)/zig-cache,$(CURDIR)/$(BUILD)/zig-cache)
ZIG_ENV   := TMPDIR=$(ZIG_TMP) ZIG_GLOBAL_CACHE_DIR=$(ZIG_CACHE) ZIG_LOCAL_CACHE_DIR=$(ZIG_CACHE)

LVGL_SRCS := $(shell find $(LVGL_DIR)/src -name '*.c' 2>/dev/null)
LVGL_OBJS := $(patsubst $(LVGL_DIR)/src/%.c,$(BUILD)/lvgl/%.o,$(LVGL_SRCS))

.PHONY: all fetch clean lvgl host host-deps wasm wasm-clean airplayd-dev airplayd-host airplay-test shell-dump-regress shell-dump-regress-record power-test display-config-test opt-reset-test audio-test sink-test visualizer-test eq-test jack-test queue-order-test artist-list-test rowmap-test sortname-test nfo-test home-tiles-test hold-test theme-test volume-cal-test loudness-calc-test loudness-test loudness-target-test mix-test mix-engine-test volume-fader-test tone-test rate-probe rate-probe-host ui-ref ui-ref-dev ref-test ref-audit ui-classic ui-classic-dev classic-audit classic-wheel-test platform-test dsp-proto-test dsp-reverb-dev dsp-reverb-host dsp-mock-provider dsp-bench dsp-reverb-test dsp-host-test dsp-sdk-test

ifeq ($(LVGL_SRCS),)
all: fetch
	@$(MAKE) --no-print-directory daemon airplayd-dev dsp-reverb-dev launcher-dev shell-dev ctl-dev
else
all: daemon airplayd-dev dsp-reverb-dev launcher-dev shell-dev ctl-dev
endif

fetch: $(LVGL_STAMP)

$(LVGL_STAMP):
	./scripts/fetch-lvgl.sh

$(BUILD)/lvgl/%.o: $(LVGL_DIR)/src/%.c $(LVGL_STAMP) lv_conf.h
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CFLAGS) -c $< -o $@

$(BUILD)/liblvgl.a: $(LVGL_OBJS)
	@mkdir -p $(dir $@)
	$(CROSS_AR) rcs $@ $^

lvgl: $(BUILD)/liblvgl.a

APP_HEADERS := $(shell find . -name '*.h' -not -path './build*' -not -path './third_party*' -not -path './platform/host*')
# Headers that live outside player/ but change every object: the panel profile
# and the presenter interface.  Editing them used to rebuild nothing
# (2026-11-24 review BLD-01).
BOARD_HEADERS := ../panel_geometry.h $(wildcard platform/include/musicos_platform/*.h)
ALL_HEADERS := $(shell find . -name '*.h' -not -path './build*' -not -path './third_party*' -not -path './platform/host*')

# ---------------------------------------------------------------------------
# Service layer (ADR-0027/0092): the audio, library, storage and config code
# must build and run without LVGL.  It used to be compiled together with the
# pages, with `-include ui/ui_scale.h` smuggling LVGL into every unit and the
# LVGL include path on every command line, so "the svc layer owns no widgets"
# was a comment rather than a rule (2026-11-24 review MNT-05).
#
# The list below is compiled into libmusicos_core.a with its own flags: no
# LVGL include directories, no ui_scale.h, no panel/UI defines.
# scripts/arch-check.py (`make lint`) re-derives the same property from the
# sources so a new #include breaks the build instead of the architecture.
# ADR-0098 Phase 1 grows this archive into the complete headless core
# (playback/queue/session/route/settings/artwork + the bt/btsink/usbdac/eq
# and power backends); the name changed with it.
# ---------------------------------------------------------------------------
CORESRCS := \
	daemon/core/player.c daemon/core/queue.c daemon/core/playback.c daemon/core/session.c daemon/core/session_path.c \
	daemon/core/route.c daemon/core/settings.c daemon/core/settings_defaults.c \
	daemon/core/frontend_prefs.c \
	daemon/core/artwork.c daemon/core/png_decode.c daemon/core/snapshot.c \
	daemon/core/keys.c daemon/core/eq_service.c daemon/core/usbdac_handover.c \
	daemon/core/btsink_handover.c daemon/core/handover.c daemon/core/queue_order.c \
	daemon/core/daemon.c daemon/core/daemon_poll.c daemon/core/daemon_scope.c \
	daemon/core/daemon_stop.c daemon/core/daemon_power.c \
	daemon/rpc/rpc.c daemon/rpc/rpc_unix.c daemon/rpc/rpc_inproc.c \
	daemon/rpc/rpc_methods.c daemon/rpc/rpc_media.c daemon/rpc/rpc_art_cache.c daemon/rpc/rpc_power.c \
	daemon/rpc/rpc_route.c daemon/rpc/rpc_bt.c daemon/rpc/rpc_wifi.c daemon/rpc/rpc_airplay.c daemon/rpc/rpc_web.c daemon/rpc/rpc_usbdac.c \
	daemon/rpc/rpc_eq.c daemon/rpc/rpc_btsink.c daemon/rpc/rpc_storage.c \
	daemon/rpc/rpc_dirs.c daemon/rpc/rpc_queue.c daemon/rpc/rpc_display.c daemon/rpc/rpc_region.c \
	daemon/rpc/rpc_frontend_prefs.c daemon/rpc/rpc_dsp.c \
	daemon/rpc/rpc_events.c daemon/rpc/rpc_ack.c daemon/rpc/rpc_op.c \
	daemon/rpc/rpc_async.c daemon/rpc/rpc_media_async.c \
	daemon/audio/audio.c daemon/audio/audio_policy.c daemon/audio/audio_settings.c \
	daemon/audio/jack.c daemon/audio/loudness.c daemon/audio/loudness_calc.c \
	daemon/audio/mix.c daemon/audio/sfx.c daemon/audio/volume.c daemon/audio/volume_cal.c \
	daemon/audio/volume_state.c daemon/audio/writer.c daemon/audio/decoder.c \
	daemon/audio/tap.c daemon/audio/out_alsa.c daemon/audio/out_airplay.c \
	daemon/media/media.c \
	daemon/library/library.c daemon/library/order.c daemon/library/returning.c daemon/library/scan.c \
	daemon/library/store.c daemon/library/dirconfig.c daemon/library/ignored.c \
	daemon/library/tracks.c daemon/library/scan_walk.c \
	daemon/bt/backend.c daemon/bt/ops.c daemon/bt/snapshot.c daemon/bt/prefs.c daemon/bt/addon.c \
	daemon/wifi/backend.c daemon/wifi/ops.c daemon/wifi/wpa_ctrl.c daemon/wifi/prefs.c \
	daemon/airplay/backend.c daemon/airplay/ipc.c \
	daemon/web/backend.c daemon/web/sync_progress.c daemon/web/revoke.c \
	daemon/btsink/backend.c daemon/btsink/buffer.c \
	daemon/usbdac/backend.c daemon/usbdac/uac_gadget.c daemon/usbdac/uac_guard.c \
	daemon/usbdac/uac_stream.c daemon/usbdac/uac_events.c \
	daemon/eq/eq_table.c daemon/eq/eq_backend.c \
	daemon/dsp/dsp_registry.c daemon/dsp/dsp_config.c daemon/dsp/dsp_host.c \
	daemon/dsp/dsp_ipc.c daemon/dsp/dsp_supervisor.c daemon/dsp/dsp_addon.c \
	daemon/dsp/dsp_routes.c \
	daemon/power/power.c daemon/power/power_backlight.c daemon/power/power_json.c \
	daemon/power/power_names.c daemon/power/power_sysfs.c \
	daemon/storage/storage.c daemon/storage/storage_usage.c \
	daemon/storage/opt_state.c \
	daemon/storage/storage_auto_mount.c daemon/storage/usb_mode_lock.c \
	shared/log.c shared/fsutil.c shared/pathcfg.c \
	shared/display_config.c shared/region_config.c shared/power_config.c shared/eq_profile.c shared/i18n.c

CORE_BUILD := $(BUILD)/core
LIBCORE    := $(BUILD)/libmusicos_core.a
CORE_OBJS  := $(addprefix $(CORE_BUILD)/,$(CORESRCS:.c=.o))
CORE_CFLAGS := $(filter-out -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src -DLV_CONF_INCLUDE_SIMPLE,$(CFLAGS))

# The archive needs the same header dependencies as the rest of the build:
# without them a header edit left stale core objects behind and the link
# silently kept the old code (2026-11-26 review P1-07).
# ---------------------------------------------------------------------------
# Shared wire layer (ADR-0100 D1).  The no-allocation JSON codec/parser, the
# MusicosTapShm ring layout and the pure biquad response math live here: both
# the daemon core and (from Phase 1) libmusicos_frontend.a link this archive,
# so neither ever has to #include a core/ header to parse JSON or read a tap.
# Compiled with the core flags (no LVGL include path), never the UI ones.
# ---------------------------------------------------------------------------
WIRESRCS   := shared/wire/json.c shared/wire/json_scan.c shared/wire/tap_shm.c shared/wire/sfx_shm.c shared/wire/dsp_shm.c shared/wire/dsp_proto.c shared/wire/eq_math.c shared/wire/strpool.c
WIRE_BUILD := $(BUILD)/wire
LIBWIRE    := $(BUILD)/libmusicos_wire.a
WIRE_OBJS  := $(addprefix $(WIRE_BUILD)/,$(WIRESRCS:.c=.o))

$(WIRE_BUILD)/%.o: %.c $(ALL_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(LIBWIRE): $(WIRE_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(CROSS_AR) rcs $@ $(WIRE_OBJS)

$(CORE_BUILD)/%.o: %.c $(ALL_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(LIBCORE): $(CORE_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(CROSS_AR) rcs $@ $(CORE_OBJS)
	@bad=$$($(CROSS_NM) -u $@ | awk '{print $$2}' | \
	  grep -E '^(lv_|ui_|page_|settings_|browser_|app_|usbdac_ui_|btsink_ui_|eq_ui_|vis_|power_ui_|player_ui_|egl|present_|gl[A-Z_])' | \
	  grep -vE '^(glob|globfree)$$' | sort -u); \
	if [ -n "$$bad" ]; then \
		echo "libmusicos_core: UI/GL symbol(s) - the core layer must stay headless" >&2; \
		echo "$$bad" | head -20 >&2; \
		rm -f $@; \
		exit 1; \
	fi; \
	echo "libmusicos_core: 0 UI/GL symbols"

$(BUILD)/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CFLAGS) -Isdk/include -Ishared/wire/include \
	  $(UI_SCALE_FLAGS) -c $< -o $@

$(BUILD)/%.o: %.cpp $(LVGL_STAMP) $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CXX) $(CFLAGS) $(UI_SCALE_FLAGS) -std=c++17 -c $< -o $@

$(BUILD)/present_selftest.o: frontends/lvgl/app/present_selftest.c platform/include/musicos_platform/present.h
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CFLAGS) -c $< -o $@

# Every translation unit that calls a Mali/EGL symbol must be listed here, or
# a new call site links against a stub that does not exist yet (P1-07).
EGL_STUB_SRCS := $(PRESENT) frontends/lvgl/visualizer/gpu_draw.c frontends/lvgl/ui/gpu_browser.c \
                 frontends/lvgl/ui/overlay_tex.c frontends/lvgl/ui/gpu_panel.c \
                 frontends/lvgl/ui/gpu_home.c frontends/lvgl/ui/gl_common.c \
                 frontends/lvgl/ui/ui_theme.c frontends/classic/classic_gpu.c \
                 frontends/classic/classic_coverflow.c
$(EGL_STUB_STAMP): ../scripts/gen-egl-stub.sh platform/include/musicos_platform/present.h $(EGL_STUB_SRCS)
	@mkdir -p "$(EGL_LINK_DIR)"
	../scripts/gen-egl-stub.sh --cc "$(CROSS_CC)" --out "$(EGL_LINK_DIR)" $(EGL_STUB_SRCS)
	@touch $@

clean:
	rm -rf build build-wm1a build-host build-host-wm1a build-host-asan build-wasm dist .tmp
	rm -f $(HOST_BIN) musicos-player-host-wm1a musicos-ui-ref-host musicos-ui-classic-host 	      musicos-shell-host musicos-shell-min-host musicosd-host musicos-airplayd-host musicos-ctl 	      $(REF_DEV_BIN) $(CLASSIC_DEV_BIN) $(CLASSIC_WHEEL_TEST_BIN) $(RPC_TEST_BIN) $(RPC_INPROC_TEST_BIN) $(MF_TEST_BIN) 	      $(TAP_LIVE_TEST_BIN) $(SESSION_TEST_BIN) $(TAP_TEST_BIN) 	      $(LAUNCHER_TEST_BIN) $(JSON_TEST_BIN) $(PNG_TEST_BIN) $(ARTWORK_TEST_BIN) 	      $(SETTINGS_TEST_BIN) $(SETTINGS_FEATURES_TEST_BIN) $(POWER_TEST_BIN) $(WIFI_TEST_BIN) $(AIRPLAY_TEST_BIN) $(DISPLAY_CONFIG_TEST_BIN) $(OPT_RESET_TEST_BIN) $(JACK_TEST_BIN) 	      $(AUDIO_TEST_BIN) $(MIX_ENGINE_TEST_BIN) $(SINK_TEST_BIN) 	      $(VOLUME_TEST_BIN) $(LOUDNESS_TARGET_TEST_BIN) $(VOLUME_CAL_TEST_BIN) 	      $(TONE_TEST_BIN) $(LOUDNESS_CALC_TEST_BIN) $(LOUDNESS_TEST_BIN) 	      $(MIX_TEST_BIN) $(VOLUME_FADER_TEST_BIN) $(VISUALIZER_TEST_BIN) 	      $(EQ_TEST_BIN) $(QUEUE_ORDER_TEST_BIN) $(ARTIST_LIST_TEST_BIN) $(HOLD_TEST_BIN) $(THEME_TEST_BIN) $(AUDIO_POLICY_TEST_BIN) 	      $(RATE_PROBE_BIN) $(RATE_PROBE_HOST_BIN) $(PLATFORM_TEST_BIN) $(DSP_PROTO_TEST_BIN) \
	      $(DSP_REVERB_HOST_BIN) $(DSP_MOCK_BIN) $(DSP_BENCH_BIN) $(DSP_REVERB_TEST_BIN) $(DSP_HOST_TEST_BIN) $(DSP_SDK_TEST_BIN)
	rm -f *.rgba *.ppm sdlaudio.raw

# ---------------------------------------------------------------------------
# Desktop debug target (Linux/macOS): a single-window SDL3 build for
# exercising the media library and UI on a PC.  Not a product build.
# SDL3 is used for host because it implements Wayland fractional scaling
# (wp_fractional_scale_v1); the wasm target still uses SDL2.
#
#   make host
#
# Requires pkg-config for: sdl3 freetype2 libavformat libavcodec
# libswresample libavutil sqlite3 libjpeg.  See player/README.md.
# ---------------------------------------------------------------------------

HOST_CC    ?= cc
HOST_CXX   ?= c++
HOST_BUILD ?= $(if $(filter wm1a,$(DEVICE)),build-host-wm1a,build-host)
HOST_BIN   ?= $(if $(filter wm1a,$(DEVICE)),musicos-player-host-wm1a,musicos-player-host)
HOST_PKGS  := sdl3 freetype2 libavformat libavcodec libswresample libavutil sqlite3 libjpeg taglib
# Applied only to the player's own sources: LVGL must keep its native units.
# _GNU_SOURCE has to come from the command line: the forced include below pulls
# in <features.h> before a source file's own `#define _GNU_SOURCE` is seen.
UI_SCALE_FLAGS := -DUI_SCALE_APPLY -D_GNU_SOURCE -include frontends/lvgl/ui/ui_scale.h

# ADR-0100 Phase 4: the shared pages include only the frozen
# musicos_frontend/mf.h facade plus the frontend-local headers; both the split
# shell and the in-process shell compile the same pages.
HOST_FRONTEND_INCLUDES := -Isdk/include -Ishared/wire/include

# make host SANITIZE=1 -> ASan+UBSan for the acceptance gate (slower, and the
# LVGL snapshot/GL path stays off, but every parser/handle bug in the service
# and UI logic shows up).
ifdef SANITIZE
SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer
SAN_LDFLAGS := -fsanitize=address,undefined
HOST_BUILD := build-host-asan
# The per-test recipes call $(HOST_CC) directly for both compile and link, so
# the sanitizer flag has to ride on the driver: HOST_CFLAGS alone never reaches
# those link lines (and the symbol version check fails without them).
HOST_CC := $(HOST_CC) $(SAN_FLAGS)
endif
HOST_CFLAGS := $(SAN_FLAGS) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -DMUSICOS_SIM -DMUSICOS_SHELL \
               -DLV_CONF_INCLUDE_SIMPLE -DMUSICOS_PANEL_H=$(PANEL_H) \
               -I. -Iplatform/host -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src \
               -Iplatform/include -pthread \
               $(shell pkg-config --cflags $(HOST_PKGS))
# GLESv2/EGL back the optional host GL path (present_sdl3.c); the libraries are
# always linked so a machine without an ES driver still starts on the
# SDL_Renderer fallback.
HOST_LDLIBS := $(SAN_LDFLAGS) $(shell pkg-config --libs $(HOST_PKGS)) -lunistring -pthread -lm -lz \
               $(shell pkg-config --libs glesv2 egl 2>/dev/null || echo -lGLESv2 -lEGL)

HOST_LVGL_OBJS := $(patsubst $(LVGL_DIR)/src/%.c,$(HOST_BUILD)/lvgl/%.o,$(LVGL_SRCS))

# The headless core gets the same treatment on the desktop target: its own
# object dir, *no* LVGL include path and no `-include ui/ui_scale.h`, and its
# own archive.  Before this, a core file that accidentally included LVGL still
# compiled on the host (review P2-04) and only the ARM build caught it.
# Device-only units the desktop/wasm targets replace with their sim/out_*
# counterparts (GDBus, ALSA, netlink, /proc power nodes).  Everything else in
# CORESRCS is portable C and must build on every target.
DEVICE_ONLY_CORE_SRCS := daemon/bt/backend.c daemon/bt/ops.c daemon/bt/snapshot.c \
                         daemon/wifi/backend.c daemon/wifi/ops.c daemon/wifi/wpa_ctrl.c \
                         daemon/airplay/backend.c daemon/airplay/ipc.c \
                         daemon/btsink/backend.c \
                         daemon/usbdac/backend.c daemon/usbdac/uac_gadget.c daemon/usbdac/uac_guard.c \
                         daemon/usbdac/uac_stream.c daemon/usbdac/uac_events.c \
                         daemon/audio/out_alsa.c daemon/power/power_sysfs.c
HOST_CORE_SRCS   := $(filter-out $(DEVICE_ONLY_CORE_SRCS),$(CORESRCS))
HOST_CORE_CFLAGS := $(filter-out -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src -DLV_CONF_INCLUDE_SIMPLE,$(HOST_CFLAGS))
HOST_CORE_OBJS   := $(addprefix $(HOST_BUILD)/hcore/,$(HOST_CORE_SRCS:.c=.o))
HOST_CORE_ARCHIVE := $(HOST_BUILD)/libmusicos_core.a
SHELL_UI_SRCS := frontends/lvgl/app/musicos_shell_ui_main.c frontends/lvgl/app/shell_ui_events.c \
                 frontends/lvgl/app/debug_state.c frontends/lvgl/app/debug_elements.c frontends/lvgl/app/shell_dump.c \
                 frontends/lvgl/app/app_peripherals.c frontends/lvgl/app/app_shell_prefs.c frontends/lvgl/app/app_runtime.c \
                 frontends/lvgl/app/shell_restore.c frontends/lvgl/app/app_ports.c \
                 frontends/lvgl/app/app_settings_wiring.c frontends/lvgl/app/app_browser_wiring.c \
                 frontends/lvgl/app/app_eq_wiring.c frontends/lvgl/app/app_path_wiring.c frontends/lvgl/app/app_usbdac_wiring.c \
                 frontends/lvgl/app/app_btsink_wiring.c frontends/lvgl/app/display_lvgl.c \
                 frontends/lvgl/ui/ui_library.c frontends/lvgl/ui/ui_sortname.c \
                 frontends/lvgl/ui/ui_sortname_pinyin.c frontends/lvgl/ui/ui_sortname_jp.c \
                 frontends/lvgl/ui/ui_nfo.c frontends/lvgl/ui/ui_art.c frontends/lvgl/ui/ui_audio.c \
                 frontends/lvgl/ui/ui.c frontends/lvgl/ui/ui_playback.c frontends/lvgl/ui/ui_volume_bt.c \
                 frontends/lvgl/ui/ui_visualizer.c frontends/lvgl/ui/ui_transport.c \
                 frontends/lvgl/ui/ui_module_dummy.c \
                 frontends/lvgl/ui/ui_fonts.c frontends/lvgl/ui/ui_scale.c frontends/lvgl/ui/ui_key.c frontends/lvgl/ui/ui_numpad.c frontends/lvgl/ui/ui_textpad.c \
                 frontends/lvgl/ui/ui_list.c frontends/lvgl/ui/ui_rowmap.c frontends/lvgl/ui/ui_list_row.c frontends/lvgl/ui/gpu_row.c \
                 frontends/lvgl/ui/ui_dialog.c frontends/lvgl/ui/ui_shell.c \
                 frontends/lvgl/ui/ui_controls.c frontends/lvgl/ui/ui_rows.c frontends/lvgl/ui/ui_ticker.c frontends/lvgl/ui/ui_unlock.c frontends/lvgl/ui/ui_level.c frontends/lvgl/ui/ui_cards.c frontends/lvgl/ui/ui_state.c frontends/lvgl/ui/ui_sheet.c \
                 frontends/lvgl/ui/ui_pick.c frontends/lvgl/ui/ui_tune.c frontends/lvgl/ui/ui_path_step.c frontends/lvgl/ui/ui_tick_ring.c frontends/lvgl/ui/ui_effects.c \
                 frontends/lvgl/ui/ui_theme.c frontends/lvgl/ui/ui_widgets.c \
                 frontends/lvgl/ui/ui_transition.c frontends/lvgl/ui/ui_gpu_bridge.c \
                 frontends/lvgl/ui/power_ui.c frontends/lvgl/ui/web_confirm_ui.c \
                 frontends/lvgl/ui/bt_addon_ui.c frontends/lvgl/ui/dsp_addon_ui.c \
                 frontends/lvgl/ui/device_warn_ui.c \
                 frontends/lvgl/ui/fonts/icons.c frontends/lvgl/ui/fonts/icons_2x.c \
                 frontends/lvgl/ui/assets/note_icon.c frontends/lvgl/ui/assets/airplay_icon.c \
                 frontends/lvgl/ui/assets/wifi_icon.c \
                 frontends/lvgl/ui/cover_thumbs.c \
                 frontends/lvgl/ui/scope.c \
                 frontends/lvgl/ui/gl_common.c frontends/lvgl/ui/gpu_browser.c \
                 frontends/lvgl/ui/gpu_home.c frontends/lvgl/ui/gpu_panel.c \
                 frontends/lvgl/ui/gpu_scene.c frontends/lvgl/ui/overlay_tex.c \
                 frontends/lvgl/page/volume.c frontends/lvgl/page/playlist.c \
                 frontends/lvgl/page/statusbar.c frontends/lvgl/page/cover.c \
                 frontends/lvgl/page/nowplaying.c frontends/lvgl/page/trackinfo.c \
                 frontends/lvgl/page/lockscreen.c frontends/lvgl/page/sync_screen.c \
                 frontends/lvgl/ui/ui_sync.c \
                 frontends/lvgl/page/quick.c frontends/lvgl/page/mini.c frontends/lvgl/page/signal_path.c \
                 frontends/lvgl/page/toast.c frontends/lvgl/page/home_tiles.c frontends/lvgl/page/pull.c \
                 frontends/lvgl/app/indev_lvgl.c \
                 frontends/lvgl/browser/browser.c frontends/lvgl/browser/browser_sheets.c \
                 frontends/lvgl/browser/m3u.c frontends/lvgl/browser/artist_image.c frontends/lvgl/browser/about.c \
                 frontends/lvgl/browser/artists.c frontends/lvgl/browser/library.c \
                 frontends/lvgl/browser/origin.c frontends/lvgl/browser/queue.c frontends/lvgl/browser/files.c frontends/lvgl/browser/items.c frontends/lvgl/browser/letters.c \
                 frontends/lvgl/browser/rows.c frontends/lvgl/browser/page_top.c frontends/lvgl/browser/collection.c \
                 frontends/lvgl/settings/ui.c frontends/lvgl/settings/page_root.c frontends/lvgl/settings/page_system.c frontends/lvgl/settings/page_accent.c frontends/lvgl/settings/page_accent_custom.c frontends/lvgl/settings/page_home_tiles.c \
                 frontends/lvgl/settings/page_sound.c frontends/lvgl/settings/page_dsp.c frontends/lvgl/settings/page_dsp_addon.c frontends/lvgl/settings/page_cal.c \
                 frontends/lvgl/settings/page_bt.c frontends/lvgl/settings/page_bt_menu.c frontends/lvgl/settings/page_bt_codec.c frontends/lvgl/settings/page_wifi.c frontends/lvgl/settings/page_airplay.c frontends/lvgl/settings/page_web.c frontends/lvgl/settings/page_region.c frontends/lvgl/settings/page_connectivity.c frontends/lvgl/settings/page_info.c frontends/lvgl/settings/page_licenses.c \
                 frontends/lvgl/settings/page_logs.c frontends/lvgl/settings/page_opt.c frontends/lvgl/settings/page_storage.c \
                 frontends/lvgl/settings/registry.c frontends/lvgl/settings/status.c \
                 frontends/lvgl/settings/nvp.c frontends/lvgl/settings/touch_test.c \
                 frontends/lvgl/eq/eq_ui.c frontends/lvgl/eq/eq_curve.c \
                 frontends/lvgl/eq/eq_sound.c frontends/lvgl/eq/eq_pro.c frontends/lvgl/eq/eq_debug.c \
                 frontends/lvgl/eq/eq_frontend.c frontends/lvgl/eq/eq_edit.c \
                 frontends/lvgl/eq/eq_profiles.c \
                 frontends/lvgl/usbdac/ui.c frontends/lvgl/usbdac/shell.c frontends/lvgl/usbdac/pages.c \
                 frontends/lvgl/btsink/ui.c frontends/lvgl/btsink/shell.c frontends/lvgl/btsink/pages.c \
                 frontends/lvgl/visualizer/ui.c frontends/lvgl/visualizer/canvas.c \
                 frontends/lvgl/visualizer/spectrum.c frontends/lvgl/visualizer/view_scope.c \
                 frontends/lvgl/visualizer/view_fft.c frontends/lvgl/visualizer/view_tape.c \
                 frontends/lvgl/visualizer/gpu_draw.c frontends/lvgl/visualizer/scene.c \
                 frontends/lvgl/visualizer/paint.c frontends/lvgl/visualizer/cassette.c \
                 frontends/lvgl/visualizer/controls.c frontends/lvgl/visualizer/chooser.c \
                 shared/wire/eq_math.c shared/eq_profile.c \
                 shared/display_config.c shared/region_config.c shared/power_config.c \
                 shared/device_identity.c \
                 shared/i18n.c \
                 shared/log.c shared/fsutil.c shared/pathcfg.c

host: host-deps $(HOST_BIN) airplayd-host dsp-reverb-host

host-deps:
	@for p in $(HOST_PKGS); do pkg-config --exists $$p || { \
	  echo "missing pkg-config dependency: $$p"; \
	  echo "Linux: install the -dev package; macOS: brew install $$p"; exit 1; }; done

$(HOST_BUILD)/lvgl/%.o: $(LVGL_DIR)/src/%.c $(LVGL_STAMP) lv_conf.h
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(HOST_BUILD)/hcore/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CORE_CFLAGS) -MMD -MP -c $< -o $@

$(HOST_CORE_ARCHIVE): $(HOST_CORE_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	ar rcs $@ $^

# The same wire layer on the desktop and wasm targets.  libmusicos_frontend.a
# will link this archive as its only core-side dependency.
HOST_WIRE_BUILD := $(HOST_BUILD)/wire
HOST_LIBWIRE    := $(HOST_BUILD)/libmusicos_wire.a
HOST_WIRE_OBJS  := $(addprefix $(HOST_WIRE_BUILD)/,$(WIRESRCS:.c=.o))

$(HOST_WIRE_BUILD)/%.o: %.c $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CORE_CFLAGS) -MMD -MP -c $< -o $@

$(HOST_LIBWIRE): $(HOST_WIRE_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	ar rcs $@ $^

# ---------------------------------------------------------------------------
# Frontend SDK (ADR-0100 Phase 1a/1b): libmusicos_frontend.a.
#
# Deliberately independent of HOST_CFLAGS: no -I. (the player root), no LVGL
# include path, no UI_SCALE_FLAGS and no -DMUSICOS_SHELL.  The only include
# roots are the SDK's own public headers and the wire facade, so any accidental
# #include "core/..." fails at preprocessing time instead of at review time.
# A11 re-derives these properties from the expanded FRONTEND_CFLAGS; A12 audits
# the archive symbols and links it closed.
# ---------------------------------------------------------------------------
FRONTEND_BUILD   := $(HOST_BUILD)/sdk
FRONTEND_SRCS    := $(wildcard sdk/src/*.c)
FRONTEND_OBJS    := $(patsubst sdk/src/%.c,$(FRONTEND_BUILD)/%.o,$(FRONTEND_SRCS))
FRONTEND_HEADERS := $(wildcard sdk/include/musicos_frontend/*.h) \
                    $(shell find shared/wire -name '*.h')
HOST_LIBFRONTEND := $(HOST_BUILD)/libmusicos_frontend.a
FRONTEND_CFLAGS  := $(SAN_FLAGS) -O1 -g -std=c99 -Wall -Wextra -Werror \
                    -pedantic -D_GNU_SOURCE -DMUSICOS_HOST \
                    -Isdk/include -Ishared/wire/include -pthread

# wire/tap_shm.h uses C11 `_Atomic`; the SDK's *public* headers stay strict
# C99 (A11 compiles each one with -std=c99), but the one implementation unit
# that maps the PCM ring needs C11 atomics.
$(FRONTEND_BUILD)/mf_media_io.o: FRONTEND_CFLAGS += -std=gnu11

$(FRONTEND_BUILD)/%.o: sdk/src/%.c $(FRONTEND_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(FRONTEND_CFLAGS) -MMD -MP -c $< -o $@

$(HOST_LIBFRONTEND): $(FRONTEND_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	ar rcs $@ $^

# ---------------------------------------------------------------------------
# Device SDK archive (ADR-0100 Phase 2a): the same sources with the cross
# toolchain and -DMUSICOS_DEVICE (which selects /run/musicos/core.sock as the
# default endpoint).  Deliberately independent of CFLAGS: no -I. (the player
# root), no LVGL include path, no UI_SCALE_FLAGS and no -DMUSICOS_SHELL, so
# the device archive is under exactly the same compile isolation as the host
# one.  A11 expands and audits this variable as well.
# ---------------------------------------------------------------------------
FRONTEND_DEV_BUILD  := $(BUILD)/sdk
FRONTEND_DEV_OBJS   := $(patsubst sdk/src/%.c,$(FRONTEND_DEV_BUILD)/%.o,$(FRONTEND_SRCS))
LIBFRONTEND_DEV     := $(BUILD)/libmusicos_frontend.a
FRONTEND_DEV_CFLAGS := -U_FILE_OFFSET_BITS -D_FILE_OFFSET_BITS=64 -O2 -g0 -std=c99 -Wall -Wextra -Werror -pedantic \
                       -D_GNU_SOURCE -DMUSICOS_DEVICE \
                       -Isdk/include -Ishared/wire/include

$(FRONTEND_DEV_BUILD)/mf_media_io.o: FRONTEND_DEV_CFLAGS += -std=gnu11

$(FRONTEND_DEV_BUILD)/%.o: sdk/src/%.c $(FRONTEND_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(FRONTEND_DEV_CFLAGS) -MMD -MP -c $< -o $@

$(LIBFRONTEND_DEV): $(FRONTEND_DEV_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(CROSS_AR) rcs $@ $^
	@bad=$$($(CROSS_NM) --defined-only $@ | awk '$$2 ~ /^[TDRB]$$/ {print $$3}' | \
	  grep -vE '^(mf_|mf__)' | sort -u); \
	if [ -n "$$bad" ]; then \
		echo "$(LIBFRONTEND_DEV): non-mf_ exported symbol(s) - the SDK surface is mf_* only (A12)" >&2; \
		echo "$$bad" | head -20 >&2; \
		rm -f $@; \
		exit 1; \
	fi
	@echo "$(LIBFRONTEND_DEV): $$($(CROSS_NM) --defined-only $@ | awk '$$2 ~ /^[TDRB]$$/' | wc -l) exported symbol(s), all mf_*"

sdk-dev: $(LIBFRONTEND_DEV)

# ---------------------------------------------------------------------------
# Platform display/input layer (ADR-0105): libmusicos_platform.a.
#
# Strictly independent of LVGL, libmusicos_frontend.a, libmusicos_core.a and
# shared/log.h: only -Iplatform/include plus the target display/input system
# headers (SDL3/GLES2 on host, SDL2 on wasm, none on device).  A16 audits
# expanded flags, standalone public headers and archive symbol purity.
# ---------------------------------------------------------------------------
PLATFORM_HEADERS     := $(wildcard platform/include/musicos_platform/*.h) \
                        platform/common/mp_log_internal.h \
                        platform/common/mp_input_queue.h
PLATFORM_HOST_SRCS   := platform/common/mp_log.c \
                        platform/common/mp_input_queue.c \
                        platform/host/present_sdl3.c \
                        platform/host/input_sdl3.c
PLATFORM_HOST_BUILD  := $(HOST_BUILD)/mp
PLATFORM_HOST_OBJS   := $(patsubst platform/%.c,$(PLATFORM_HOST_BUILD)/%.o,$(PLATFORM_HOST_SRCS))
HOST_LIBPLATFORM     := $(HOST_BUILD)/libmusicos_platform.a
PLATFORM_HOST_CFLAGS := $(SAN_FLAGS) -O1 -g -std=c99 -Wall -Wextra -Werror \
                        -D_GNU_SOURCE -DMUSICOS_HOST -Iplatform/include \
                        $(shell pkg-config --cflags sdl3) \
                        $(shell pkg-config --cflags glesv2 egl 2>/dev/null)

$(PLATFORM_HOST_BUILD)/%.o: platform/%.c $(PLATFORM_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(PLATFORM_HOST_CFLAGS) -MMD -MP -c $< -o $@

$(HOST_LIBPLATFORM): $(PLATFORM_HOST_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	ar rcs $@ $^

PLATFORM_DEV_SRCS    := platform/common/mp_log.c \
                        platform/common/mp_input_queue.c \
                        platform/device/present_fbdev.c \
                        platform/device/present_fbdev_upload.c \
                        platform/device/input_evdev.c
PLATFORM_DEV_HEADERS := $(PLATFORM_HEADERS) \
                        platform/device/present_fbdev_gl.h \
                        platform/device/present_fbdev_internal.h
PLATFORM_DEV_BUILD   := $(BUILD)/mp
PLATFORM_DEV_OBJS    := $(patsubst platform/%.c,$(PLATFORM_DEV_BUILD)/%.o,$(PLATFORM_DEV_SRCS))
LIBPLATFORM_DEV      := $(BUILD)/libmusicos_platform.a
PLATFORM_DEV_CFLAGS  := -O3 -g0 -std=c99 -Wall -Wextra -Werror \
                        -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard \
                        -ffunction-sections -fdata-sections \
                        -D_GNU_SOURCE -DMUSICOS_DEVICE -Iplatform/include
ifeq ($(DEBUG),1)
PLATFORM_DEV_CFLAGS += -DMUSICOS_DEBUG
endif

$(PLATFORM_DEV_BUILD)/%.o: platform/%.c $(PLATFORM_DEV_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(PLATFORM_DEV_CFLAGS) -MMD -MP -c $< -o $@

$(LIBPLATFORM_DEV): $(PLATFORM_DEV_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(CROSS_AR) rcs $@ $^

PLATFORM_TEST_BIN := platform_test
platform-test: tests/platform_input_test.c platform/common/mp_input_queue.c \
               platform/common/mp_input_queue.h platform/include/musicos_platform/input.h
	$(HOST_CC) -O1 -g -std=c99 -Wall -Wextra -Werror -D_GNU_SOURCE -I. -Iplatform/include \
	  -o $(PLATFORM_TEST_BIN) tests/platform_input_test.c platform/common/mp_input_queue.c
	./$(PLATFORM_TEST_BIN)

platform-host: $(HOST_LIBPLATFORM)
platform-dev: $(LIBPLATFORM_DEV)

# Architecture guardrails (scripts/arch-check.py).  Cheap enough for every
# commit: it re-derives the svc/ui boundary from the sources.  A11/A12/A16
# audit the built archives, so they must exist before the checks run.
lint: $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) $(HOST_LIBPLATFORM)
	@python3 ../scripts/arch-check.py

$(HOST_BUILD)/liblvgl.a: $(HOST_LVGL_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(HOST_BUILD)/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_FRONTEND_INCLUDES) $(UI_SCALE_FLAGS) -c $< -o $@

$(HOST_BUILD)/%.o: %.cpp $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CXX) $(HOST_CFLAGS) $(UI_SCALE_FLAGS) -std=c++17 -c $< -o $@

$(HOST_BUILD)/present_selftest.o: frontends/lvgl/app/present_selftest.c platform/include/musicos_platform/present.h
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

# ---------------------------------------------------------------------------
# WebAssembly experience build (ADR-0059)
#
#   scripts/wasm-deps.sh     ffmpeg + taglib for wasm (once, ~10 min)
#   make wasm                -> dist/index.html + index.wasm + index.data
#   scripts/wasm-serve.py    static server with the COOP/COEP headers
#
# Needs emscripten on PATH.  On Arch the pacman package installs the wrappers
# in /usr/lib/emscripten, and the Emscripten cache must be writable:
#
#   PATH=/usr/lib/emscripten:$PATH EM_CACHE=$PWD/../.tmp/emcache make wasm
#
# The demo library (wasm/demo-media) is not committed; see
# scripts/wasm-demo-media.sh and scripts/wasm-font.sh.
# ---------------------------------------------------------------------------

WASM_EMCC  ?= emcc
WASM_CXX   ?= em++
WASM_AR    ?= emar
WASM_BUILD ?= build-wasm
WASM_DIST  ?= dist
WASM_DEPS  ?= ../.tools/wasm-deps
WASM_TMP   := $(CURDIR)/$(WASM_BUILD)/tmp

WASM_FLAGS := -O2 -pthread -DMUSICOS_HOST -DMUSICOS_WASM -DMUSICOS_SIM -DMUSICOS_SHELL -DMUSICOS_INPROC \
              -DLV_CONF_INCLUDE_SIMPLE -DMUSICOS_PANEL_H=800 \
              -I. -Isdk/include -Ishared/wire/include -Iplatform/host -Iplatform/wasm/include \
              -I$(LVGL_DIR) -I$(LVGL_DIR)/include \
              -I$(LVGL_DIR)/src -Iplatform/include -I$(WASM_DEPS)/include \
              -sUSE_SDL=2 -sUSE_FREETYPE=1 -sUSE_SQLITE3=1 \
              -sUSE_LIBJPEG=1 -sUSE_ZLIB=1

WASM_LVGL_OBJS := $(patsubst $(LVGL_DIR)/src/%.c,$(WASM_BUILD)/lvgl/%.o,$(LVGL_SRCS))
# Replace every real GPU scene with its stub: the wasm build has no EGL context
# and platform/wasm/present_sdl2.c provides no present_gpu_* implementation.
HOST_GPU_SRCS := frontends/lvgl/ui/gpu_home.c frontends/lvgl/ui/gpu_browser.c \
                 frontends/lvgl/ui/gpu_panel.c frontends/lvgl/ui/gl_common.c \
                 frontends/lvgl/ui/overlay_tex.c frontends/lvgl/visualizer/gpu_draw.c
WASM_GPU_SRCS := frontends/lvgl/ui/gpu_home_stub.c frontends/lvgl/ui/gpu_browser_stub.c \
                 frontends/lvgl/ui/gpu_panel_stub.c frontends/lvgl/ui/gl_common_stub.c \
                 frontends/lvgl/ui/overlay_tex_stub.c frontends/lvgl/visualizer/gpu_draw_stub.c

# The browser has no AF_UNIX transport.  The daemon itself runs in-process on
# the same core, hooked to the shell through RpcInproc (daemon/core/daemon.c inproc
# mode), so only rpc_unix.c is excluded from the web link.
WASM_CORE_EXCLUDE := daemon/rpc/rpc_unix.c
WASM_CORE_SRCS := $(filter-out $(WASM_CORE_EXCLUDE),$(HOST_CORE_SRCS))
WASM_CORE_CFLAGS := $(filter-out -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src -DLV_CONF_INCLUDE_SIMPLE,$(WASM_FLAGS))
# The wasm frontend is the same full-UI shell as desktop, with wasm presenter
# and input drivers (always 1x / 480x800, so drop 2x-only symbol font faces).
WASM_2X_FONT_SRCS := frontends/lvgl/ui/fonts/icons_2x.c
WASM_SHELL_UI_SRCS := $(filter-out $(HOST_GPU_SRCS) $(WIRESRCS) $(HOST_CORE_SRCS) $(WASM_2X_FONT_SRCS),$(SHELL_UI_SRCS))
WASM_APP_SRCS  := $(WASM_SHELL_UI_SRCS) platform/inproc/shell_inproc.c \
                  platform/sim/bt_sim.c platform/sim/wifi_sim.c platform/sim/airplay_sim.c platform/sim/btsink_sim.c platform/sim/usbdac_sim.c \
                  platform/sim/power_sim.c platform/sim/sim.c \
                  $(WASM_CORE_SRCS) $(WIRESRCS) $(FRONTEND_SRCS) $(WASM_GPU_SRCS) \
                  platform/wasm/out_web.c platform/wasm/sd_web.c platform/wasm/web_media.c \
                  platform/wasm/unistring_shim.c
WASM_CORE_OBJS := $(addprefix $(WASM_BUILD)/hcore/,$(WASM_CORE_SRCS:.c=.o))
WASM_APP_OBJS  := $(patsubst %.c,$(WASM_BUILD)/%.o,$(filter-out $(WASM_CORE_SRCS),$(WASM_APP_SRCS))) \
                  $(WASM_CORE_OBJS) \
                  $(WASM_BUILD)/daemon/media/taglib_probe.o \
                  $(WASM_BUILD)/present_selftest.o
PLATFORM_WASM_SRCS   := platform/common/mp_log.c \
                        platform/common/mp_input_queue.c \
                        platform/wasm/present_sdl2.c \
                        platform/wasm/input_web.c
PLATFORM_WASM_BUILD  := $(WASM_BUILD)/mp
PLATFORM_WASM_OBJS   := $(patsubst platform/%.c,$(PLATFORM_WASM_BUILD)/%.o,$(PLATFORM_WASM_SRCS))
WASM_LIBPLATFORM     := $(WASM_BUILD)/libmusicos_platform.a
PLATFORM_WASM_CFLAGS := -O2 -pthread -std=c99 -Wall -Wextra -Werror \
                        -D_GNU_SOURCE -DMUSICOS_WASM -Iplatform/include -sUSE_SDL=2
WASM_LIBS      := $(WASM_DEPS)/lib/libavformat.a $(WASM_DEPS)/lib/libavcodec.a \
                  $(WASM_DEPS)/lib/libswresample.a $(WASM_DEPS)/lib/libavutil.a \
                  $(WASM_DEPS)/lib/libtag.a

wasm: $(WASM_DIST)/index.html

$(WASM_BUILD)/lvgl/%.o: $(LVGL_DIR)/src/%.c $(LVGL_STAMP) lv_conf.h
	@mkdir -p $(dir $@) $(WASM_TMP)
	TMPDIR=$(WASM_TMP) $(WASM_EMCC) $(WASM_FLAGS) -c $< -o $@

$(WASM_BUILD)/liblvgl.a: $(WASM_LVGL_OBJS)
	@mkdir -p $(dir $@)
	$(WASM_AR) rcs $@ $^

$(WASM_BUILD)/hcore/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@) $(WASM_TMP)
	TMPDIR=$(WASM_TMP) $(WASM_EMCC) $(WASM_CORE_CFLAGS) -c $< -o $@

$(WASM_BUILD)/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@) $(WASM_TMP)
	TMPDIR=$(WASM_TMP) $(WASM_EMCC) $(WASM_FLAGS) $(UI_SCALE_FLAGS) -c $< -o $@

$(WASM_BUILD)/%.o: %.cpp $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@) $(WASM_TMP)
	TMPDIR=$(WASM_TMP) $(WASM_CXX) $(WASM_FLAGS) -std=c++17 -c $< -o $@

$(PLATFORM_WASM_BUILD)/%.o: platform/%.c $(PLATFORM_HEADERS)
	@mkdir -p $(dir $@) $(WASM_TMP)
	TMPDIR=$(WASM_TMP) $(WASM_EMCC) $(PLATFORM_WASM_CFLAGS) -c $< -o $@

$(WASM_LIBPLATFORM): $(PLATFORM_WASM_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(WASM_AR) rcs $@ $^

$(WASM_BUILD)/present_selftest.o: frontends/lvgl/app/present_selftest.c $(LVGL_STAMP) platform/include/musicos_platform/present.h
	@mkdir -p $(dir $@) $(WASM_TMP)
	TMPDIR=$(WASM_TMP) $(WASM_EMCC) $(WASM_FLAGS) -c $< -o $@

$(WASM_DIST)/index.html: $(WASM_APP_OBJS) $(WASM_LIBPLATFORM) $(WASM_BUILD)/liblvgl.a $(WASM_LIBS) platform/wasm/shell.html platform/wasm/audio.js platform/wasm/wasm-audio-worklet.js \
                  $(wildcard platform/wasm/demo-media) \
                  platform/wasm/assets/font.otf Makefile
	@mkdir -p $(WASM_DIST) $(WASM_TMP)
	@test -f platform/wasm/assets/font.otf || { \
	  echo "missing platform/wasm/assets/font.otf - run scripts/wasm-font.sh" >&2; exit 1; }
	TMPDIR=$(WASM_TMP) $(WASM_CXX) $(WASM_FLAGS) -o $@ $(WASM_APP_OBJS) \
	  $(WASM_LIBPLATFORM) $(WASM_BUILD)/liblvgl.a $(WASM_LIBS) \
	  -sALLOW_MEMORY_GROWTH=0 -sINITIAL_MEMORY=256MB \
	  -sSTACK_SIZE=1MB -sPTHREAD_POOL_SIZE=4 -sFORCE_FILESYSTEM=1 \
	  -sEXIT_RUNTIME=0 -sASSERTIONS=1 \
	  -sEXPORTED_RUNTIME_METHODS=FS,callMain,ENV,HEAPU8,ccall \
	  -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -lGL \
	  -sEXPORTED_FUNCTIONS=_main,_sim_set_battery,_sim_set_charger,_sim_poweroff,_sim_usb_host,_sim_usb_play,_sim_sink_push,_web_key_push,_web_sd_rescan,_web_font_attach_fallback,_web_media_on_ready \
	  --shell-file platform/wasm/shell.html --pre-js platform/wasm/audio.js --pre-js platform/wasm/sdcard.js --pre-js platform/wasm/remote_media.js \
	  --preload-file platform/wasm/assets/font.otf@/data/font.otf \
	  --preload-file platform/wasm/demo-media/Music@/contents/Music
	cp platform/wasm/wasm-audio-worklet.js $(WASM_DIST)/
	@ls -lh $(WASM_DIST)

wasm-clean:
	rm -rf $(WASM_BUILD) $(WASM_DIST)

# ---------------------------------------------------------------------------
# Host unit test for the power state machine (no LVGL, no audio, no sysfs).
#   make power-test && ./power_test
# ---------------------------------------------------------------------------
POWER_TEST_BIN := power_test

power-test: $(HOST_BUILD)/daemon/power/power.o $(HOST_BUILD)/daemon/power/power_backlight.o \
            $(HOST_BUILD)/shared/power_config.o $(HOST_BUILD)/daemon/power/power_names.o \
            $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o tests/power_test.c \
            shared/power.h daemon/power/power_internal.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(POWER_TEST_BIN) tests/power_test.c $(HOST_BUILD)/daemon/power/power.o \
	  $(HOST_BUILD)/daemon/power/power_backlight.o $(HOST_BUILD)/shared/power_config.o \
	  $(HOST_BUILD)/daemon/power/power_names.o $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	@ls -lh $(POWER_TEST_BIN)

WIFI_TEST_BIN := wifi_test
wifi-test: $(HOST_BUILD)/hcore/daemon/wifi/prefs.o $(HOST_BUILD)/platform/sim/wifi_sim.o \
           $(HOST_BUILD)/daemon/power/power.o $(HOST_BUILD)/daemon/power/power_backlight.o \
           $(HOST_BUILD)/shared/power_config.o $(HOST_BUILD)/daemon/power/power_names.o \
           $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o $(HOST_BUILD)/hcore/shared/pathcfg.o \
           $(HOST_BUILD)/libmusicos_wire.a tests/wifi_test.c daemon/wifi/backend.h daemon/wifi/private.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -DMUSICOS_SIM \
	  -I. -o $(WIFI_TEST_BIN) tests/wifi_test.c \
	  $(HOST_BUILD)/hcore/daemon/wifi/prefs.o $(HOST_BUILD)/platform/sim/wifi_sim.o \
	  $(HOST_BUILD)/daemon/power/power.o $(HOST_BUILD)/daemon/power/power_backlight.o \
	  $(HOST_BUILD)/shared/power_config.o $(HOST_BUILD)/daemon/power/power_names.o \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o $(HOST_BUILD)/hcore/shared/pathcfg.o \
	  $(HOST_BUILD)/libmusicos_wire.a -lpthread
	@./$(WIFI_TEST_BIN)

# Host unit test for the persisted hardware-acceleration switches.
#   make display-config-test && ./display_config_test
DISPLAY_CONFIG_TEST_BIN := display_config_test

display-config-test: $(HOST_BUILD)/shared/display_config.o $(HOST_BUILD)/shared/log.o \
                     $(HOST_BUILD)/shared/fsutil.o tests/display_config_test.c shared/display_config.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(DISPLAY_CONFIG_TEST_BIN) tests/display_config_test.c \
	  $(HOST_BUILD)/shared/display_config.o $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	@ls -lh $(DISPLAY_CONFIG_TEST_BIN)

# Host unit test for hardware-vs-image identity checking (NVP vs /etc/musicos-release).
#   make device-identity-test && ./device_identity_test
DEVICE_IDENTITY_TEST_BIN := device_identity_test

device-identity-test: tests/device_identity_test.c shared/device_identity.c shared/device_identity.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(DEVICE_IDENTITY_TEST_BIN) tests/device_identity_test.c \
	  shared/device_identity.c
	@ls -lh $(DEVICE_IDENTITY_TEST_BIN)

# Host unit test for /opt3 usage analysis and selective reset.
#   make opt-reset-test && ./opt_reset_test
OPT_RESET_TEST_BIN := opt_reset_test

opt-reset-test: $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/pathcfg.o \
                $(HOST_BUILD)/shared/fsutil.o \
                tests/opt_reset_test.c daemon/storage/opt_state.c daemon/storage/opt_state.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(OPT_RESET_TEST_BIN) tests/opt_reset_test.c \
	  daemon/storage/opt_state.c \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/pathcfg.o \
	  $(HOST_BUILD)/shared/fsutil.o
	@ls -lh $(OPT_RESET_TEST_BIN)

# Host unit test for the CXD3778GF headphone switch reader (ADR-0065).
#   make jack-test && ./jack_test
JACK_TEST_BIN := jack_test

jack-test: tests/jack_test.c daemon/audio/jack.c daemon/audio/jack.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(JACK_TEST_BIN) tests/jack_test.c daemon/audio/jack.c
	./$(JACK_TEST_BIN)

# Host integration test for the audio engine (SDL disk driver, no sound card).
#   make audio-test && ./audio_test
AUDIO_TEST_BIN := audio_test

audio-test: host-deps tests/audio_test.c daemon/audio/sample_convert.h daemon/audio/output.h \
            $(HOST_BUILD)/shared/pathcfg.o $(HOST_BUILD)/daemon/audio/audio.o \
            $(HOST_BUILD)/daemon/audio/decoder.o $(HOST_BUILD)/daemon/audio/writer.o \
            $(HOST_BUILD)/daemon/audio/tap.o $(HOST_BUILD)/daemon/audio/volume.o \
            $(HOST_BUILD)/daemon/audio/audio_policy.o $(HOST_BUILD)/daemon/audio/volume_cal.o \
            $(HOST_BUILD)/daemon/audio/audio_settings.o $(HOST_BUILD)/daemon/audio/loudness_calc.o \
            $(HOST_BUILD)/daemon/audio/loudness.o $(HOST_BUILD)/daemon/audio/mix.o \
            $(HOST_BUILD)/daemon/audio/sfx.o $(HOST_BUILD)/shared/wire/sfx_shm.o \
            $(HOST_BUILD)/daemon/audio/jack.o $(HOST_BUILD)/daemon/audio/out_sdl.o \
            $(HOST_BUILD)/daemon/audio/out_airplay.o $(HOST_BUILD)/platform/sim/airplay_sim.o \
            $(HOST_BUILD)/daemon/dsp/dsp_registry.o $(HOST_BUILD)/daemon/dsp/dsp_config.o \
            $(HOST_BUILD)/daemon/dsp/dsp_host.o $(HOST_BUILD)/daemon/dsp/dsp_ipc.o \
            $(HOST_BUILD)/daemon/dsp/dsp_supervisor.o $(HOST_BUILD)/daemon/dsp/dsp_routes.o $(HOST_LIBWIRE) \
            $(HOST_BUILD)/daemon/media/media.o $(HOST_BUILD)/daemon/media/taglib_probe.o \
            $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(AUDIO_TEST_BIN) tests/audio_test.c $(HOST_BUILD)/daemon/audio/audio.o \
	  $(HOST_BUILD)/daemon/audio/decoder.o $(HOST_BUILD)/daemon/audio/writer.o \
	  $(HOST_BUILD)/daemon/audio/tap.o $(HOST_BUILD)/daemon/audio/volume.o $(HOST_BUILD)/daemon/audio/audio_policy.o \
	  $(HOST_BUILD)/daemon/audio/volume_cal.o $(HOST_BUILD)/daemon/audio/audio_settings.o \
	  $(HOST_BUILD)/daemon/audio/loudness_calc.o $(HOST_BUILD)/daemon/audio/loudness.o $(HOST_BUILD)/daemon/audio/mix.o \
	  $(HOST_BUILD)/daemon/audio/sfx.o $(HOST_BUILD)/shared/wire/sfx_shm.o \
	  $(HOST_BUILD)/daemon/audio/jack.o $(HOST_BUILD)/daemon/audio/out_sdl.o \
	  $(HOST_BUILD)/daemon/audio/out_airplay.o $(HOST_BUILD)/platform/sim/airplay_sim.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_registry.o $(HOST_BUILD)/daemon/dsp/dsp_config.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_host.o $(HOST_BUILD)/daemon/dsp/dsp_ipc.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_supervisor.o $(HOST_BUILD)/daemon/dsp/dsp_routes.o $(HOST_LIBWIRE) \
	  $(HOST_BUILD)/daemon/media/media.o $(HOST_BUILD)/daemon/media/taglib_probe.o $(HOST_BUILD)/shared/pathcfg.o \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o \
	  -lSDL3 -lavformat -lavcodec -lswresample -lavutil -ltag -lunistring -lsqlite3 -lstdc++ -lpthread -lm -lz
	@ls -lh $(AUDIO_TEST_BIN)

# Engine + mix session integration (ADR-0091 stage 3): the first acceptance
# gate - local pause/seek/stop/restart never interrupts the external source.
#   make mix-engine-test && ./mix_engine_test
MIX_ENGINE_TEST_BIN := mix_engine_test

mix-engine-test: host-deps tests/mix_engine_test.c daemon/audio/mix.h daemon/audio/output.h \
            $(HOST_BUILD)/shared/pathcfg.o $(HOST_BUILD)/daemon/audio/audio.o \
            $(HOST_BUILD)/daemon/audio/decoder.o $(HOST_BUILD)/daemon/audio/writer.o \
            $(HOST_BUILD)/daemon/audio/tap.o $(HOST_BUILD)/daemon/audio/volume.o \
            $(HOST_BUILD)/daemon/audio/audio_policy.o $(HOST_BUILD)/daemon/audio/volume_cal.o \
            $(HOST_BUILD)/daemon/audio/audio_settings.o $(HOST_BUILD)/daemon/audio/loudness_calc.o \
            $(HOST_BUILD)/daemon/audio/loudness.o $(HOST_BUILD)/daemon/audio/mix.o \
            $(HOST_BUILD)/daemon/audio/sfx.o $(HOST_BUILD)/shared/wire/sfx_shm.o \
            $(HOST_BUILD)/daemon/audio/jack.o $(HOST_BUILD)/daemon/audio/out_sdl.o \
            $(HOST_BUILD)/daemon/audio/out_airplay.o $(HOST_BUILD)/platform/sim/airplay_sim.o \
            $(HOST_BUILD)/daemon/dsp/dsp_registry.o $(HOST_BUILD)/daemon/dsp/dsp_config.o \
            $(HOST_BUILD)/daemon/dsp/dsp_host.o $(HOST_BUILD)/daemon/dsp/dsp_ipc.o \
            $(HOST_BUILD)/daemon/dsp/dsp_supervisor.o $(HOST_BUILD)/daemon/dsp/dsp_routes.o $(HOST_LIBWIRE) \
            $(HOST_BUILD)/daemon/media/media.o $(HOST_BUILD)/daemon/media/taglib_probe.o \
            $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(MIX_ENGINE_TEST_BIN) tests/mix_engine_test.c $(HOST_BUILD)/daemon/audio/audio.o \
	  $(HOST_BUILD)/daemon/audio/decoder.o $(HOST_BUILD)/daemon/audio/writer.o \
	  $(HOST_BUILD)/daemon/audio/tap.o $(HOST_BUILD)/daemon/audio/volume.o $(HOST_BUILD)/daemon/audio/audio_policy.o \
	  $(HOST_BUILD)/daemon/audio/volume_cal.o $(HOST_BUILD)/daemon/audio/audio_settings.o \
	  $(HOST_BUILD)/daemon/audio/loudness_calc.o $(HOST_BUILD)/daemon/audio/loudness.o $(HOST_BUILD)/daemon/audio/mix.o \
	  $(HOST_BUILD)/daemon/audio/sfx.o $(HOST_BUILD)/shared/wire/sfx_shm.o \
	  $(HOST_BUILD)/daemon/audio/jack.o $(HOST_BUILD)/daemon/audio/out_sdl.o \
	  $(HOST_BUILD)/daemon/audio/out_airplay.o $(HOST_BUILD)/platform/sim/airplay_sim.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_registry.o $(HOST_BUILD)/daemon/dsp/dsp_config.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_host.o $(HOST_BUILD)/daemon/dsp/dsp_ipc.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_supervisor.o $(HOST_BUILD)/daemon/dsp/dsp_routes.o $(HOST_LIBWIRE) \
	  $(HOST_BUILD)/daemon/media/media.o $(HOST_BUILD)/daemon/media/taglib_probe.o $(HOST_BUILD)/shared/pathcfg.o \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o \
	  -lSDL3 -lavformat -lavcodec -lswresample -lavutil -ltag -lunistring -lsqlite3 -lstdc++ -lpthread -lm -lz
	@ls -lh $(MIX_ENGINE_TEST_BIN)

# Host unit test for the receiver ring/resampler (no ALSA, no Bluetooth).
#   make sink-test
SINK_TEST_BIN := sink_test

sink-test: tests/btsink_buffer_test.c daemon/btsink/buffer.c daemon/btsink/buffer.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -I. \
	  -o $(SINK_TEST_BIN) tests/btsink_buffer_test.c daemon/btsink/buffer.c -lpthread -lm
	./$(SINK_TEST_BIN)

# Host unit test for the always-on volume memory (no LVGL, no audio).
#   make volume-test
VOLUME_TEST_BIN := volume_test

volume-test: tests/volume_test.c daemon/audio/volume_state.c daemon/audio/volume_state.h shared/pathcfg.c shared/pathcfg.h $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(VOLUME_TEST_BIN) tests/volume_test.c daemon/audio/volume_state.c shared/pathcfg.c \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	./$(VOLUME_TEST_BIN)

# Host unit test for the measured DAC volume-step curve (no LVGL, no audio).
# Per-route loudness target: audio.conf round-trip and the external trim
# (no LVGL, no ALSA; the test stubs audio_refresh_output()).
LOUDNESS_TARGET_TEST_BIN := loudness_target_test

loudness-target-test: tests/loudness_target_test.c daemon/audio/audio_settings.c \
                      daemon/audio/audio_settings.h daemon/audio/audio.h shared/pathcfg.c shared/pathcfg.h \
                      $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(LOUDNESS_TARGET_TEST_BIN) tests/loudness_target_test.c \
	  daemon/audio/audio_settings.c shared/pathcfg.c $(HOST_BUILD)/shared/log.o \
	  $(HOST_BUILD)/shared/fsutil.o -lm
	./$(LOUDNESS_TARGET_TEST_BIN)

#   make volume-cal-test
VOLUME_CAL_TEST_BIN := volume_cal_test

volume-cal-test: tests/volume_cal_test.c daemon/audio/volume_cal.c daemon/audio/volume_cal.h shared/pathcfg.c shared/pathcfg.h $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(VOLUME_CAL_TEST_BIN) tests/volume_cal_test.c daemon/audio/volume_cal.c \
	  shared/pathcfg.c $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o -lm
	./$(VOLUME_CAL_TEST_BIN)

# Host check for the synthetic calibration tone (level, stereo, 1 kHz).
#   make tone-test
TONE_TEST_BIN := tone_test

# Host BS.1770 analyzer check (synthetic 1 kHz tones).
LOUDNESS_CALC_TEST_BIN := loudness_calc_test

loudness-calc-test: tests/loudness_calc_test.c daemon/audio/loudness_calc.c daemon/audio/loudness_calc.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(LOUDNESS_CALC_TEST_BIN) tests/loudness_calc_test.c daemon/audio/loudness_calc.c -lm
	./$(LOUDNESS_CALC_TEST_BIN)

# Host lazy worker + DB check on a generated wav.
LOUDNESS_TEST_BIN := loudness_test

loudness-test: tests/loudness_test.c daemon/audio/loudness.c daemon/audio/loudness.h \
               daemon/audio/loudness_calc.c daemon/audio/loudness_calc.h \
               daemon/media/media.c daemon/media/media.h daemon/media/taglib_probe.h \
               shared/pathcfg.c shared/pathcfg.h $(HOST_BUILD)/daemon/media/taglib_probe.o \
               $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(LOUDNESS_TEST_BIN) tests/loudness_test.c daemon/audio/loudness.c daemon/audio/loudness_calc.c \
	  daemon/media/media.c $(HOST_BUILD)/daemon/media/taglib_probe.o shared/pathcfg.c \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o \
	  -lavformat -lavcodec -lswresample -lavutil -lsqlite3 -ltag -lunistring -lstdc++ \
	  -lpthread -lm -lz
	./$(LOUDNESS_TEST_BIN)

# Stage-1 mix session tests (ADR-0091).  mix_test.c includes mix.c
# white-box to exercise sum_chunk() directly.
MIX_TEST_BIN := mix_test

# Pure level solver (ADR-0092 D2 / MNT-05): no locks, no I/O, so the whole
# routing matrix is enumerated here.
AUDIO_POLICY_TEST_BIN := audio_policy_test

audio-policy-test: tests/audio_policy_test.c daemon/audio/audio_policy.c daemon/audio/audio_policy.h
	$(HOST_CC) $(SAN_FLAGS) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(AUDIO_POLICY_TEST_BIN) tests/audio_policy_test.c \
	  daemon/audio/audio_policy.c -lm $(SAN_LDFLAGS)
	./$(AUDIO_POLICY_TEST_BIN)

mix-test: tests/mix_test.c daemon/audio/mix.c daemon/audio/mix.h daemon/audio/output.h $(HOST_BUILD)/shared/log.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(MIX_TEST_BIN) tests/mix_test.c $(HOST_BUILD)/shared/log.o \
	  -lswresample -lavutil -lpthread -lm
	./$(MIX_TEST_BIN)

# Source-fader coordinate round-trip (ADR-0091 D4, review P1-3).
VOLUME_FADER_TEST_BIN := volume_fader_test

volume-fader-test: tests/volume_fader_test.c daemon/core/volume_fader.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -I. \
	  -o $(VOLUME_FADER_TEST_BIN) tests/volume_fader_test.c -lm
	./$(VOLUME_FADER_TEST_BIN)

# ---------------------------------------------------------------------------
# Control plane (ADR-0098 Phase 2): the daemon and the two-process regression.
# The daemon links the core archive only - it must never pull LVGL/EGL, which
# is what `make lint` and the DT_NEEDED audit check.
# ---------------------------------------------------------------------------
# Raw-line test helper: only the protocol tests use it; the product shell,
# daemon, ctl and SDK never link it (ADR-0100 Phase 4).
CLIENT_CORE_SRCS := tests/raw_client.c tests/raw_op_wait.c shared/wire/json_scan.c

DAEMON_BIN     := musicosd-host
MUSICOSD_CTL   := musicos-ctl
# Device binaries live in $(BUILD), never in the source tree: Buildroot passes
# a per-device absolute build dir, so a clean checkout cannot accidentally
# install (or cross-package) a stale binary left by another device
# (2026-12-03 split review P0-01).
CTL_DEV_BIN    := $(BUILD)/musicos-ctl.arm
DAEMON_HOST_SRCS := daemon/musicosd_main.c shared/wire/json_scan.c
DAEMON_HOST_OBJS := $(patsubst %.c,$(HOST_BUILD)/daemon/%.o,$(DAEMON_HOST_SRCS))

$(HOST_BUILD)/daemon/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(filter-out -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src -DLV_CONF_INCLUDE_SIMPLE,$(HOST_CFLAGS)) -c $< -o $@

$(HOST_BUILD)/daemon/audio/out_sdl_daemon.o: daemon/audio/out_sdl.c $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(filter-out -I$(LVGL_DIR) -I$(LVGL_DIR)/include -I$(LVGL_DIR)/src -DLV_CONF_INCLUDE_SIMPLE,$(HOST_CFLAGS)) -c $< -o $@

# The desktop daemon replaces the device-only backends with their sim
# counterparts, exactly like the in-process host player does.
DAEMON_HOST_SIM := $(HOST_BUILD)/platform/sim/bt_sim.o $(HOST_BUILD)/platform/sim/wifi_sim.o $(HOST_BUILD)/platform/sim/airplay_sim.o $(HOST_BUILD)/platform/sim/btsink_sim.o \
                   $(HOST_BUILD)/platform/sim/usbdac_sim.o $(HOST_BUILD)/platform/sim/power_sim.o \
                   $(HOST_BUILD)/platform/sim/sim.o $(HOST_BUILD)/daemon/media/taglib_probe.o

# No FreeType / EGL / GLES2: the daemon never renders, and DT_NEEDED is part
# of the ADR's acceptance (D1).  SDL3 stays for the desktop audio backend.
DAEMON_HOST_PKGS  := sdl3 libavformat libavcodec libswresample libavutil sqlite3 libjpeg taglib
DAEMON_HOST_LDLIBS := $(SAN_LDFLAGS) $(shell pkg-config --libs $(DAEMON_HOST_PKGS)) \
                      -lunistring -pthread -lm -lz

$(DAEMON_BIN): $(DAEMON_HOST_OBJS) $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o \
               $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(DAEMON_HOST_SIM)
	$(HOST_CXX) -o $@ $(DAEMON_HOST_OBJS) $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o \
	  $(DAEMON_HOST_SIM) $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(DAEMON_HOST_LDLIBS)
	@echo "musicosd DT_NEEDED:"; readelf -d $@ | grep NEEDED | sed 's/.*\[//;s/\]//' | tr '\n' ' '; echo
	@ls -lh $@

daemon-host: $(DAEMON_BIN)

# ---------------------------------------------------------------------------
# Desktop in-process shell (ADR-0100 Phase 4): the same full-UI shell sources
# as the split frontend plus the daemon in-process runtime.  No AF_UNIX
# socket: musicos-shell-ui reaches core through RpcInproc exactly like the
# browser build; core formula/backends are the shared daemon sources.
# ---------------------------------------------------------------------------
HOST_INPROC_BUILD := $(HOST_BUILD)/inproc
HOST_INPROC_SRCS  := $(filter-out $(HOST_CORE_SRCS) $(WIRESRCS),$(SHELL_UI_SRCS)) platform/inproc/shell_inproc.c
HOST_INPROC_OBJS  := $(patsubst %.c,$(HOST_INPROC_BUILD)/%.o,$(HOST_INPROC_SRCS))

$(HOST_INPROC_BUILD)/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS) $(BOARD_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -DMUSICOS_INPROC $(HOST_FRONTEND_INCLUDES) $(UI_SCALE_FLAGS) -c $< -o $@

$(HOST_BIN): $(HOST_INPROC_OBJS) $(HOST_BUILD)/present_selftest.o \
             $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(HOST_CORE_ARCHIVE) \
             $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) $(HOST_LIBPLATFORM) $(HOST_BUILD)/liblvgl.a \
             $(DAEMON_HOST_SIM)
	$(HOST_CXX) -o $@ $(HOST_INPROC_OBJS) $(HOST_BUILD)/present_selftest.o \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) \
	  $(HOST_LIBPLATFORM) $(HOST_BUILD)/liblvgl.a $(HOST_LDLIBS)
	@ls -lh $@

# ---------------------------------------------------------------------------
# Debug CLI (ADR-0100 Phase 2a): `musicos-ctl` is a pure SDK + wire client.
#
# It links only the SDK and wire archives, never the legacy client or core.
# The SDK owns the protocol engine for --status/--watch; the raw
# `METHOD [PARAMS_JSON]` and `--events MS` debugging paths keep using exactly
# the same two archives but speak JSON lines through mf_transport_unix() +
# wire/json, so no debug-only method ever leaks into mf_commands.h.
# ---------------------------------------------------------------------------
CTL_SRCS       := tools/ctl/musicos_ctl_main.c tools/ctl/ctl_raw.c tools/ctl/ctl_names.c \
                  tools/ctl/ctl_view.c tools/ctl/ctl_watch.c
CTL_HEADERS    := tools/ctl/ctl_raw.h tools/ctl/ctl_names.h tools/ctl/ctl_view.h tools/ctl/ctl_watch.h
CTL_CFLAGS     := -O2 -g -std=c99 -Wall -Wextra -Wno-unused-parameter \
                  -D_GNU_SOURCE -DMUSICOS_HOST -Isdk/include -Ishared/wire/include
CTL_DEV_CFLAGS := -O2 -g0 -std=c99 -Wall -Wextra -Wno-unused-parameter \
                  -D_GNU_SOURCE -DMUSICOS_DEVICE -Isdk/include -Ishared/wire/include

$(MUSICOSD_CTL): $(CTL_SRCS) $(CTL_HEADERS) $(HOST_LIBFRONTEND) $(HOST_LIBWIRE)
	$(HOST_CC) $(CTL_CFLAGS) -o $@ $(CTL_SRCS) \
	  $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) -lpthread -lm
	@ls -lh $@

ctl: $(MUSICOSD_CTL)

$(CTL_DEV_BIN): $(CTL_SRCS) $(CTL_HEADERS) $(LIBFRONTEND_DEV) $(LIBWIRE)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CTL_DEV_CFLAGS) $(LDFLAGS) -o $(CTL_DEV_BIN) $(CTL_SRCS) \
	  $(LIBFRONTEND_DEV) $(LIBWIRE) -lpthread -lm
	@ls -lh $(CTL_DEV_BIN)

ctl-dev: $(CTL_DEV_BIN)

# ---------------------------------------------------------------------------
# Device daemon binary: `musicosd` (S90musicosd).  Links the core archive and
# the device libraries only; no LVGL, no EGL/GLES2, no FreeType.
# ---------------------------------------------------------------------------
DAEMON_DEV_BIN := $(BUILD)/musicosd
DAEMON_LDLIBS  := -lavformat -lavcodec -lswresample -lavutil -lasound -ljpeg \
                  -lsqlite3 -ltag -lunistring -lgio-2.0 -lgobject-2.0 -lglib-2.0 \
                  -lpthread -lm -lz

$(BUILD)/daemon/musicosd_main.o: daemon/musicosd_main.c $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CORE_CFLAGS) -I. -c $< -o $@

# taglib_probe is C++ and lives outside the archive (daemon/media/media.c calls it).
$(DAEMON_DEV_BIN): $(BUILD)/daemon/musicosd_main.o $(BUILD)/daemon/media/taglib_probe.o $(LIBCORE) $(LIBWIRE) $(FT_DEP)
	$(ZIG_ENV) $(CROSS_CXX) $(LDFLAGS) -o $@ $(BUILD)/daemon/musicosd_main.o \
	  $(BUILD)/daemon/media/taglib_probe.o $(LIBCORE) $(LIBWIRE) $(DAEMON_LDLIBS)
	@ls -lh $@

daemon: $(DAEMON_DEV_BIN)

# ---------------------------------------------------------------------------
# Standalone AirPlay 2 Sender daemon: `musicos-airplayd` (ADR-0102).
# Pure-C process isolated from musicosd; links only libcrypto + pthread + m.
# ---------------------------------------------------------------------------
AIRPLAYD_SRCS     := airplayd/main.c airplayd/sender.c airplayd/sender_setup.c airplayd/sender_rtp.c \
                     airplayd/mdns.c airplayd/crypto.c airplayd/bplist.c airplayd/tlv8.c
AIRPLAYD_HEADERS  := $(wildcard airplayd/*.h) shared/airplay_proto.h
AIRPLAYD_DEV_BIN  := $(BUILD)/musicos-airplayd
AIRPLAYD_HOST_BIN := musicos-airplayd-host

$(AIRPLAYD_DEV_BIN): $(AIRPLAYD_SRCS) $(AIRPLAYD_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) -O2 -g0 -Wall -Wextra -Wno-unused-parameter \
	  -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard \
	  -ffunction-sections -fdata-sections -I. -I$(STAGING)/usr/include \
	  $(LDFLAGS) -o $@ $(AIRPLAYD_SRCS) -L$(STAGING)/usr/lib -lcrypto -lm -pthread
	@ls -lh $@

airplayd-dev: $(AIRPLAYD_DEV_BIN)

$(AIRPLAYD_HOST_BIN): $(AIRPLAYD_SRCS) $(AIRPLAYD_HEADERS)
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -I. \
	  -o $@ $(AIRPLAYD_SRCS) -lcrypto -lm -pthread
	@ls -lh $@

airplayd-host: $(AIRPLAYD_HOST_BIN)

# ---------------------------------------------------------------------------
# MIT open-source reference DSP provider: `musicos-dsp-reverb` (RFC-0004).
# Links ONLY libmusicos_wire.a + libm + pthread; zero musicosd headers.
# ---------------------------------------------------------------------------
DSP_REVERB_SRCS     := dsp/reverb/reverb_core.c dsp/reverb/main.c
DSP_REVERB_HEADERS  := dsp/reverb/reverb_core.h shared/wire/dsp_shm.h shared/wire/dsp_proto.h shared/wire/json.h
DSP_REVERB_DEV_BIN  := $(BUILD)/musicos-dsp-reverb
DSP_REVERB_HOST_BIN := musicos-dsp-reverb-host
DSP_MOCK_BIN        := dsp_mock_provider
DSP_BENCH_BIN       := dsp_bench

$(DSP_REVERB_DEV_BIN): $(DSP_REVERB_SRCS) $(DSP_REVERB_HEADERS) $(LIBWIRE)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) -O3 -g0 -std=c99 -Wall -Wextra -Werror -pedantic \
	  -D_GNU_SOURCE -DMUSICOS_DEVICE -U_FILE_OFFSET_BITS -D_FILE_OFFSET_BITS=64 \
	  -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard \
	  -ffunction-sections -fdata-sections -Ishared/wire/include \
	  $(LDFLAGS) -o $@ $(DSP_REVERB_SRCS) $(LIBWIRE) -lm -pthread
	@ls -lh $@

dsp-reverb-dev: $(DSP_REVERB_DEV_BIN)

$(DSP_REVERB_HOST_BIN): $(DSP_REVERB_SRCS) $(DSP_REVERB_HEADERS) $(HOST_LIBWIRE)
	$(HOST_CC) $(SAN_FLAGS) -O2 -g -std=c99 -Wall -Wextra -Werror -pedantic \
	  -D_GNU_SOURCE -DMUSICOS_HOST -Ishared/wire/include \
	  -o $@ $(DSP_REVERB_SRCS) $(HOST_LIBWIRE) -lm -pthread $(SAN_LDFLAGS)
	chmod 0755 $@
	@ls -lh $@

dsp-reverb-host: $(DSP_REVERB_HOST_BIN)

$(DSP_MOCK_BIN): tests/dsp_mock_provider.c $(HOST_LIBWIRE) shared/wire/dsp_shm.h shared/wire/dsp_proto.h shared/wire/json.h
	$(HOST_CC) $(SAN_FLAGS) -O1 -g -std=c99 -Wall -Wextra -Werror -pedantic \
	  -D_GNU_SOURCE -DMUSICOS_HOST -Ishared/wire/include \
	  -o $@ tests/dsp_mock_provider.c $(HOST_LIBWIRE) -lm -pthread $(SAN_LDFLAGS)
	chmod 0755 $@

dsp-mock-provider: $(DSP_MOCK_BIN)

$(DSP_BENCH_BIN): tests/dsp_bench.c dsp/reverb/reverb_core.c dsp/reverb/reverb_core.h $(HOST_LIBWIRE) $(DSP_REVERB_HOST_BIN)
	$(HOST_CC) $(SAN_FLAGS) -O2 -g -std=c99 -Wall -Wextra -Werror -pedantic \
	  -D_GNU_SOURCE -DMUSICOS_HOST -Ishared/wire/include \
	  -o $@ tests/dsp_bench.c dsp/reverb/reverb_core.c $(HOST_LIBWIRE) -lm -pthread $(SAN_LDFLAGS)

dsp-bench: $(DSP_BENCH_BIN)
	./$(DSP_BENCH_BIN) ./$(DSP_REVERB_HOST_BIN) 200

AIRPLAY_TEST_BIN := airplay_test
airplay-test: tests/airplay_test.c airplayd/tlv8.c airplayd/bplist.c airplayd/crypto.c \
              airplayd/sender_setup.c airplayd/sender_rtp.c airplayd/sender.c $(HOST_BUILD)/platform/sim/airplay_sim.o \
              daemon/audio/audio_policy.c $(HOST_BUILD)/shared/log.o $(AIRPLAYD_HEADERS)
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -DMUSICOS_SIM \
	  -I. -o $(AIRPLAY_TEST_BIN) tests/airplay_test.c airplayd/tlv8.c airplayd/bplist.c \
	  airplayd/crypto.c airplayd/sender_setup.c airplayd/sender_rtp.c airplayd/sender.c \
	  $(HOST_BUILD)/platform/sim/airplay_sim.o daemon/audio/audio_policy.c \
	  $(HOST_BUILD)/shared/log.o -lcrypto -lm -lpthread
	./$(AIRPLAY_TEST_BIN)

# Live SHM continuity (P1: 10 Hz publishing used to drop most frames).
TAP_LIVE_TEST_BIN := tap_live_test

tap-live-test: tests/tap_live_test.c shared/wire/tap_shm.c $(CLIENT_CORE_SRCS) \
               shared/wire/json.c $(DAEMON_BIN)
	$(HOST_CC) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(TAP_LIVE_TEST_BIN) tests/tap_live_test.c shared/wire/tap_shm.c \
	  $(CLIENT_CORE_SRCS) shared/wire/json.c -lpthread -lm
	./$(TAP_LIVE_TEST_BIN)

# Session restore must run before the daemon's first-track selection.
SESSION_TEST_BIN := session_test

session-test: tests/session_test.c $(CLIENT_CORE_SRCS) shared/wire/json.c $(DAEMON_BIN)
	$(HOST_CC) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(SESSION_TEST_BIN) tests/session_test.c $(CLIENT_CORE_SRCS) shared/wire/json.c -lm
	./$(SESSION_TEST_BIN)

# Data-plane ring (ADR-0098 D4): publisher/reader, wrap and stale mapping.
TAP_TEST_BIN := tap_test

tap-test: tests/tap_shm_test.c shared/wire/tap_shm.c shared/wire/tap_shm.h
	$(HOST_CC) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(TAP_TEST_BIN) tests/tap_shm_test.c shared/wire/tap_shm.c -lpthread
	./$(TAP_TEST_BIN)

# Frontend-to-daemon SFX PCM ring & libswresample mixing (RFC-0001).
SFX_TEST_BIN := sfx_shm_test

sfx-shm-test: tests/sfx_shm_test.c shared/wire/sfx_shm.c shared/wire/sfx_shm.h \
              daemon/audio/sfx.c daemon/audio/sfx.h daemon/audio/audio_settings.c \
              $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o \
              $(HOST_BUILD)/shared/pathcfg.o
	$(HOST_CC) $(SAN_FLAGS) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -Ishared/wire/include \
	  -o $(SFX_TEST_BIN) tests/sfx_shm_test.c shared/wire/sfx_shm.c \
	  daemon/audio/sfx.c daemon/audio/audio_settings.c \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o \
	  $(HOST_BUILD)/shared/pathcfg.o \
	  -lswresample -lavutil -lm -lpthread $(SAN_LDFLAGS)
	./$(SFX_TEST_BIN)

# MIT DSP provider protocol & SHM/doorbell transport (RFC-0004).
DSP_PROTO_TEST_BIN := dsp_proto_test

dsp-proto-test: tests/dsp_proto_test.c shared/wire/dsp_shm.c shared/wire/dsp_shm.h \
                shared/wire/dsp_proto.c shared/wire/dsp_proto.h
	$(HOST_CC) $(SAN_FLAGS) -O1 -g -Wall -Wextra -Werror -pedantic -std=c99 -D_GNU_SOURCE \
	  -DMUSICOS_HOST -Ishared/wire/include \
	  -o $(DSP_PROTO_TEST_BIN) tests/dsp_proto_test.c shared/wire/dsp_shm.c shared/wire/dsp_proto.c \
	  -lm -lpthread $(SAN_LDFLAGS)
	./$(DSP_PROTO_TEST_BIN)

DSP_REVERB_TEST_BIN := dsp_reverb_test

dsp-reverb-test: tests/dsp_reverb_test.c $(HOST_LIBWIRE) $(DSP_REVERB_HOST_BIN) $(DSP_MOCK_BIN)
	$(HOST_CC) $(SAN_FLAGS) -O1 -g -std=c99 -Wall -Wextra -Werror -pedantic -D_GNU_SOURCE \
	  -DMUSICOS_HOST -Ishared/wire/include \
	  -o $(DSP_REVERB_TEST_BIN) tests/dsp_reverb_test.c $(HOST_LIBWIRE) \
	  -lm -lpthread $(SAN_LDFLAGS)
	./$(DSP_REVERB_TEST_BIN)

DSP_HOST_TEST_BIN := dsp_host_test

dsp-host-test: host-deps tests/dsp_host_test.c $(DSP_REVERB_HOST_BIN) $(DSP_MOCK_BIN) \
               $(HOST_BUILD)/shared/pathcfg.o $(HOST_BUILD)/daemon/audio/audio.o \
               $(HOST_BUILD)/daemon/audio/decoder.o $(HOST_BUILD)/daemon/audio/writer.o \
               $(HOST_BUILD)/daemon/audio/tap.o $(HOST_BUILD)/daemon/audio/volume.o \
               $(HOST_BUILD)/daemon/audio/audio_policy.o $(HOST_BUILD)/daemon/audio/volume_cal.o \
               $(HOST_BUILD)/daemon/audio/audio_settings.o $(HOST_BUILD)/daemon/audio/loudness_calc.o \
               $(HOST_BUILD)/daemon/audio/loudness.o $(HOST_BUILD)/daemon/audio/mix.o \
               $(HOST_BUILD)/daemon/audio/sfx.o $(HOST_BUILD)/shared/wire/sfx_shm.o \
               $(HOST_BUILD)/daemon/audio/jack.o $(HOST_BUILD)/daemon/audio/out_sdl.o \
               $(HOST_BUILD)/daemon/audio/out_airplay.o $(HOST_BUILD)/platform/sim/airplay_sim.o \
               $(HOST_BUILD)/daemon/dsp/dsp_registry.o $(HOST_BUILD)/daemon/dsp/dsp_config.o \
               $(HOST_BUILD)/daemon/dsp/dsp_host.o $(HOST_BUILD)/daemon/dsp/dsp_ipc.o \
               $(HOST_BUILD)/daemon/dsp/dsp_supervisor.o $(HOST_BUILD)/daemon/dsp/dsp_routes.o $(HOST_LIBWIRE) \
               $(HOST_BUILD)/daemon/media/media.o $(HOST_BUILD)/daemon/media/taglib_probe.o \
               $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) $(SAN_FLAGS) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(DSP_HOST_TEST_BIN) tests/dsp_host_test.c \
	  $(HOST_BUILD)/daemon/audio/audio.o $(HOST_BUILD)/daemon/audio/decoder.o $(HOST_BUILD)/daemon/audio/writer.o \
	  $(HOST_BUILD)/daemon/audio/tap.o $(HOST_BUILD)/daemon/audio/volume.o $(HOST_BUILD)/daemon/audio/audio_policy.o \
	  $(HOST_BUILD)/daemon/audio/volume_cal.o $(HOST_BUILD)/daemon/audio/audio_settings.o \
	  $(HOST_BUILD)/daemon/audio/loudness_calc.o $(HOST_BUILD)/daemon/audio/loudness.o $(HOST_BUILD)/daemon/audio/mix.o \
	  $(HOST_BUILD)/daemon/audio/sfx.o $(HOST_BUILD)/shared/wire/sfx_shm.o \
	  $(HOST_BUILD)/daemon/audio/jack.o $(HOST_BUILD)/daemon/audio/out_sdl.o \
	  $(HOST_BUILD)/daemon/audio/out_airplay.o $(HOST_BUILD)/platform/sim/airplay_sim.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_registry.o $(HOST_BUILD)/daemon/dsp/dsp_config.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_host.o $(HOST_BUILD)/daemon/dsp/dsp_ipc.o \
	  $(HOST_BUILD)/daemon/dsp/dsp_supervisor.o $(HOST_BUILD)/daemon/dsp/dsp_routes.o $(HOST_LIBWIRE) \
	  $(HOST_BUILD)/daemon/media/media.o $(HOST_BUILD)/daemon/media/taglib_probe.o $(HOST_BUILD)/shared/pathcfg.o \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o \
	  -lSDL3 -lavformat -lavcodec -lswresample -lavutil -ltag -lunistring -lsqlite3 -lstdc++ -lpthread -lm -lz $(SAN_LDFLAGS)
	./$(DSP_HOST_TEST_BIN)

# ---------------------------------------------------------------------------
# musicos-shell-host: the split LVGL frontend.  Links LVGL, SDL3 and the SDK
# archives - never FFmpeg/ALSA/SQLite/TagLib/GLib.  The link line is the
# enforcement: an accidental backend dependency fails to link instead of
# sneaking into DT_NEEDED.
# ---------------------------------------------------------------------------
SHELL_BIN      := musicos-shell-host

# ---------------------------------------------------------------------------
# Full-UI shell (ADR-0100 Phase 2b/3): the real pages + SDK projections,
# linked with the same flags as the split product shell.  The old single-process
# entry point and compat_shim are gone (Phase 4).
# ---------------------------------------------------------------------------
SHELL_UI_OBJS := $(patsubst %.c,$(HOST_BUILD)/shellui/%.o,$(SHELL_UI_SRCS))

$(HOST_BUILD)/shellui/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -DMUSICOS_SHELL -DMUSICOS_SPLIT_SHELL $(UI_SCALE_FLAGS) \
	  -Isdk/include -Ishared/wire/include -c $< -o $@

shell-ui-audit: musicos-shell-ui-host
	@! readelf -d musicos-shell-ui-host | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	  || (echo "full-UI shell links a forbidden library"; exit 1)
	@echo "shell-ui-audit: OK (no FFmpeg/ALSA/SQLite/TagLib/GLib)"

# The shell is the full UI (pages + projection layer); it is what
# shell-audit and shell-render-test exercise.
shell shell-ui: $(SHELL_BIN)

$(SHELL_BIN): $(SHELL_UI_OBJS) $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) $(HOST_LIBPLATFORM) $(HOST_BUILD)/liblvgl.a
	$(HOST_CXX) -o $@ $(HOST_BUILD)/shellui/frontends/lvgl/app/musicos_shell_ui_main.o \
	  $(filter-out %/frontends/lvgl/app/musicos_shell_ui_main.o,$(SHELL_UI_OBJS)) \
	  $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) $(HOST_LIBPLATFORM) $(HOST_BUILD)/liblvgl.a $(SHELL_LDLIBS)
	@echo "musicos-shell DT_NEEDED:"; readelf -d $@ | grep NEEDED | \
	  sed 's/.*\[//;s/\]//' | tr '\n' ' '; echo

# ---------------------------------------------------------------------------
# Device shell (S91musicos-ui's /usr/bin/musicos-shell): the full UI, same
# pages and projections as the host build, with the fbdev/EGL presenter and the
# device touch/key driver.
# ---------------------------------------------------------------------------
SHELL_DEV_BIN := $(BUILD)/musicos-shell.arm
SHELL_DEV_UI_SRCS := $(SHELL_UI_SRCS)
SHELL_DEV_UI_OBJS := $(patsubst %.c,$(BUILD)/shellui/%.o,$(SHELL_DEV_UI_SRCS))

$(BUILD)/shellui/%.o: %.c $(LVGL_STAMP) $(APP_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CFLAGS) -DMUSICOS_SHELL -DMUSICOS_SPLIT_SHELL $(UI_SCALE_FLAGS) \
	  -Isdk/include -Ishared/wire/include -c $< -o $@

$(SHELL_DEV_BIN): $(SHELL_DEV_UI_OBJS) $(BUILD)/libmusicos_frontend.a $(BUILD)/libmusicos_wire.a $(LIBPLATFORM_DEV) $(BUILD)/liblvgl.a $(FT_DEP) $(EGL_STUB_STAMP)
	$(ZIG_ENV) $(CROSS_CXX) $(LDFLAGS) -o $@ $(SHELL_DEV_UI_OBJS) \
	  $(BUILD)/libmusicos_frontend.a $(BUILD)/libmusicos_wire.a $(LIBPLATFORM_DEV) $(BUILD)/liblvgl.a $(FT_LDLIBS) \
	  -L$(EGL_LINK_DIR) -L$(STAGING)/usr/lib -lEGL -lGLESv2 \
	  -lpthread -lm -lz
	@ls -lh $@

shell-dev shell-dev-full: $(SHELL_DEV_BIN)

# ---------------------------------------------------------------------------
# Reference frontend (ADR-0100 Phase 2b): musicos-ui-ref.
#
# The zero-exemption proof that libmusicos_frontend.a is a replaceable
# frontend boundary: no compat_shim/, no player/ui/, no LVGL, no core header.
# It links the SDK + wire archives, the shared `present` platform layer and
# (on the desktop) the libc-ish log helper, then paints a BGRA framebuffer
# with the boot UI's bitmap font.
#
#   make ui-ref        host binary   (desktop window)
#   make ui-ref-dev    ARM binary    (device, fbdev/EGL present)
#   make ref-test      two-process smoke (skips without a display)
#   make ref-audit     A13/A14 + DT_NEEDED zero-exemption gate
#
# `log.c` is the only shared core source: the desktop presenter calls LOG_*,
# and A13 explicitly exempts the libc-ish helpers.  It is compiled with the
# reference frontend's own flags so the archive never sees an LVGL include.
# ---------------------------------------------------------------------------
REF_BIN        := musicos-ui-ref-host
REF_DEV_BIN    := $(BUILD)/musicos-ui-ref.arm
REF_SRCS       := frontends/ref/ref_main.c frontends/ref/ref_ui.c
REF_HEADERS    := frontends/ref/ref_ui.h
REF_BUILD      := $(HOST_BUILD)/ref
REF_OBJS       := $(patsubst %.c,$(REF_BUILD)/%.o,$(REF_SRCS))
REF_CFLAGS     := $(SAN_FLAGS) -O1 -g -std=c99 -Wall -Wextra -Werror \
                  -DMUSICOS_HOST -DMUSICOS_PANEL_H=$(PANEL_H) \
                  -Isdk/include -Ishared/wire/include -Iplatform/include -I../bootui
REF_LDLIBS     := $(SAN_LDFLAGS) $(shell pkg-config --libs sdl3 glesv2 egl) \
                  -lz -lpthread -lm

$(REF_BUILD)/%.o: %.c $(REF_HEADERS) $(FRONTEND_HEADERS) $(PLATFORM_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(REF_CFLAGS) -MMD -MP -c $< -o $@

$(REF_BIN): $(REF_OBJS) $(HOST_LIBPLATFORM) $(HOST_LIBFRONTEND) $(HOST_LIBWIRE)
	$(HOST_CXX) -o $@ $(REF_OBJS) $(HOST_LIBPLATFORM) \
	  $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) $(REF_LDLIBS)
	@echo "musicos-ui-ref DT_NEEDED:"; readelf -d $@ | grep NEEDED | \
	  sed 's/.*\[//;s/\]//' | tr '\n' ' '; echo

ui-ref: $(REF_BIN)

# ARM rules: identical compile isolation, device presenter, no FreeType/LVGL.
REF_DEV_SRCS   := $(REF_SRCS)
REF_DEV_OBJS   := $(patsubst %.c,$(BUILD)/ref/%.o,$(REF_DEV_SRCS))
REF_DEV_CFLAGS := -O2 -g0 -std=c99 -Wall -Wextra -Werror \
                  -DMUSICOS_DEVICE -DMUSICOS_PANEL_H=$(PANEL_H) \
                  -Isdk/include -Ishared/wire/include -Iplatform/include -I../bootui

$(BUILD)/ref/%.o: %.c $(REF_HEADERS) $(FRONTEND_HEADERS) $(PLATFORM_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(REF_DEV_CFLAGS) -MMD -MP -c $< -o $@

$(REF_DEV_BIN): $(REF_DEV_OBJS) $(LIBPLATFORM_DEV) $(LIBFRONTEND_DEV) $(LIBWIRE) $(EGL_STUB_STAMP)
	@mkdir -p $(dir $@)
	$(ZIG_ENV) $(CROSS_CXX) $(LDFLAGS) -o $@ $(REF_DEV_OBJS) $(LIBPLATFORM_DEV) \
	  $(LIBFRONTEND_DEV) $(LIBWIRE) -L$(EGL_LINK_DIR) -L$(STAGING)/usr/lib \
	  -lEGL -lGLESv2 -lpthread -lm -lz
	@ls -lh $@

ui-ref-dev: $(REF_DEV_BIN)

# The reference frontend is the zero-exemption case: 0 backend includes (A13),
# 0 shadow symbols against the daemon (A14) and no media-stack DT_NEEDED.
ref-audit: $(REF_BIN) $(HOST_CORE_ARCHIVE)
	@! readelf -d $(REF_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	  || (echo "$(REF_BIN) links a forbidden library"; readelf -d $(REF_BIN) | grep NEEDED; exit 1)
	@if [ -f $(REF_DEV_BIN) ]; then \
	  ! readelf -d $(REF_DEV_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	    || (echo "$(REF_DEV_BIN) links a forbidden library"; exit 1); fi
	@python3 ../scripts/arch-check.py --only A13,A14
	@echo "ref-audit: OK (A13/A14 zero exemption; no FFmpeg/ALSA/SQLite/TagLib/GLib)"

# Two-process smoke: cold-start handshake, frame dump, playback reflected.
ref-test: $(REF_BIN) $(DAEMON_BIN) $(MUSICOSD_CTL)
	REF_BIN=./$(REF_BIN) DAEMON=./$(DAEMON_BIN) CTL=./$(MUSICOSD_CTL) \
	  DB=build/dump-fixtures/library.db MUSIC=build/dump-fixtures/Music \
	  ./tests/ref_smoke_test.sh

# ---------------------------------------------------------------------------
# Listening-focused Classic Click Wheel frontend (docs/ipod-frontend.md,
# ADR-0105): musicos-ui-classic.
#
# Built strictly on libmusicos_platform.a + libmusicos_frontend.a +
# libmusicos_wire.a + FreeType (zero LVGL, zero daemon headers, zero -I.).
# ---------------------------------------------------------------------------
CLASSIC_BIN     := musicos-ui-classic-host
CLASSIC_DEV_BIN := $(BUILD)/musicos-ui-classic.arm
CLASSIC_SRCS    := frontends/classic/classic_main.c \
                   frontends/classic/classic_gfx.c \
                   frontends/classic/classic_gpu.c \
                   frontends/classic/classic_coverflow.c \
                   frontends/classic/classic_font.c \
                   frontends/classic/classic_art.c \
                   frontends/classic/classic_library.c \
                   frontends/classic/classic_wheel.c \
                   frontends/classic/classic_lists.c \
                   frontends/classic/classic_nav.c \
                   frontends/classic/classic_sfx.c \
                   frontends/classic/classic_prefs.c \
                   frontends/classic/classic_render.c
CLASSIC_HEADERS := $(wildcard frontends/classic/*.h)
CLASSIC_BUILD   := $(HOST_BUILD)/classic
CLASSIC_OBJS    := $(patsubst %.c,$(CLASSIC_BUILD)/%.o,$(CLASSIC_SRCS))
CLASSIC_CFLAGS  := $(SAN_FLAGS) -O2 -g -std=c99 -Wall -Wextra -Werror \
                   -D_GNU_SOURCE -DMUSICOS_HOST -DMUSICOS_PANEL_H=$(PANEL_H) \
                   -Isdk/include -Ishared/wire/include -Iplatform/include \
                   $(shell pkg-config --cflags freetype2)
CLASSIC_LDLIBS  := $(SAN_LDFLAGS) $(shell pkg-config --libs sdl3 freetype2 glesv2 egl) \
                   -lz -lpthread -lm

$(CLASSIC_BUILD)/%.o: %.c $(CLASSIC_HEADERS) $(FRONTEND_HEADERS) $(PLATFORM_HEADERS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(CLASSIC_CFLAGS) -MMD -MP -c $< -o $@

$(CLASSIC_BIN): $(CLASSIC_OBJS) $(HOST_LIBPLATFORM) $(HOST_LIBFRONTEND) $(HOST_LIBWIRE)
	$(HOST_CXX) -o $@ $(CLASSIC_OBJS) $(HOST_LIBPLATFORM) \
	  $(HOST_LIBFRONTEND) $(HOST_LIBWIRE) $(CLASSIC_LDLIBS)
	@echo "musicos-ui-classic DT_NEEDED:"; readelf -d $@ | grep NEEDED | \
	  sed 's/.*\[//;s/\]//' | tr '\n' ' '; echo

ui-classic: $(CLASSIC_BIN)

CLASSIC_DEV_OBJS   := $(patsubst %.c,$(BUILD)/classic/%.o,$(CLASSIC_SRCS))
CLASSIC_DEV_CFLAGS := -O3 -g0 -std=c99 -Wall -Wextra -Werror \
                      -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard \
                      -ffunction-sections -fdata-sections \
                      -D_GNU_SOURCE -DMUSICOS_DEVICE -DMUSICOS_PANEL_H=$(PANEL_H) \
                      -Isdk/include -Ishared/wire/include -Iplatform/include \
                      $(FT_CPPFLAGS)

$(BUILD)/classic/%.o: %.c $(CLASSIC_HEADERS) $(FRONTEND_HEADERS) $(PLATFORM_HEADERS)
	@mkdir -p $(dir $@) $(ZIG_TMP) $(ZIG_CACHE)
	$(ZIG_ENV) $(CROSS_CC) $(CLASSIC_DEV_CFLAGS) -MMD -MP -c $< -o $@

$(CLASSIC_DEV_BIN): $(CLASSIC_DEV_OBJS) $(LIBPLATFORM_DEV) $(LIBFRONTEND_DEV) $(LIBWIRE) $(EGL_STUB_STAMP) $(FT_DEP)
	@mkdir -p $(dir $@)
	$(ZIG_ENV) $(CROSS_CXX) $(LDFLAGS) -o $@ $(CLASSIC_DEV_OBJS) $(LIBPLATFORM_DEV) \
	  $(LIBFRONTEND_DEV) $(LIBWIRE) $(FT_LDLIBS) -L$(EGL_LINK_DIR) -L$(STAGING)/usr/lib \
	  -lEGL -lGLESv2 -lpthread -lm -lz
	@ls -lh $@

ui-classic-dev: $(CLASSIC_DEV_BIN)

classic-audit: $(CLASSIC_BIN) $(HOST_CORE_ARCHIVE)
	@! readelf -d $(CLASSIC_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	  || (echo "$(CLASSIC_BIN) links a forbidden library"; readelf -d $(CLASSIC_BIN) | grep NEEDED; exit 1)
	@if [ -f $(CLASSIC_DEV_BIN) ]; then \
	  ! readelf -d $(CLASSIC_DEV_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	    || (echo "$(CLASSIC_DEV_BIN) links a forbidden library"; exit 1); fi
	@python3 ../scripts/arch-check.py --only A13,A14
	@echo "classic-audit: OK (A13/A14 zero exemption; no FFmpeg/ALSA/SQLite/TagLib/GLib)"

CLASSIC_WHEEL_TEST_BIN := classic_wheel_test
classic-wheel-test: tests/classic_wheel_test.c frontends/classic/classic_wheel.c \
                    frontends/classic/classic_wheel.h frontends/classic/classic_app.h
	$(HOST_CC) -O1 -g -std=c99 -Wall -Wextra -Werror -D_GNU_SOURCE \
	  -Ifrontends/classic -Isdk/include -Iplatform/include \
	  -o $(CLASSIC_WHEEL_TEST_BIN) tests/classic_wheel_test.c \
	  frontends/classic/classic_wheel.c -lm
	./$(CLASSIC_WHEEL_TEST_BIN)

# Frame-level regression for the split frontend (record once with
# SHELL_DUMP_RECORD=1, then compare byte for byte).
shell-dump-check: $(SHELL_BIN) $(DAEMON_BIN)
	SHELL_DUMP_BASE=$(CURDIR)/../../.frame-baseline-shell ./scripts/shell-dump-check.sh

# The full matrix through the split frontend (ADR-0100 Phase 3 prerequisite):
# 67 software states + 7 GPU scenes rendered by musicos-shell-host against a
# per-frame musicosd-host fixture.  Record once with
# `make shell-dump-regress-record`, then this compares byte for byte.
SHELL_REGRESS_BASE ?= $(CURDIR)/../../.frame-baseline-shell-regress
SHELL_REGRESS_GPU_BASE ?= $(CURDIR)/../../.frame-baseline-shell-regress-gpu
shell-dump-regress: $(SHELL_BIN) $(DAEMON_BIN) $(MUSICOSD_CTL)
	python3 scripts/dump-regress.py check $(SHELL_REGRESS_BASE) --shell --fixtures
	python3 scripts/dump-regress.py check $(SHELL_REGRESS_GPU_BASE) --gpu --shell --fixtures
	python3 scripts/dump-regress.py --gpu-smoke --shell --fixtures

shell-dump-regress-record: $(SHELL_BIN) $(DAEMON_BIN) $(MUSICOSD_CTL)
	python3 scripts/dump-regress.py record $(SHELL_REGRESS_BASE) --shell --fixtures
	python3 scripts/dump-regress.py record $(SHELL_REGRESS_GPU_BASE) --gpu --shell --fixtures

# Two-process render smoke (skips without a display).
shell-render-test: $(SHELL_BIN) $(DAEMON_BIN) $(MUSICOSD_CTL) tests/shell_render_test.sh
	./tests/shell_render_test.sh

# Nothing from the media stack may appear in the shell's DT_NEEDED, and the
# ADR-0100 A14 shadow-symbol ratchet runs against the *host* ELF: the ARM
# build/musicos-shell.arm is linked with -s (stripped, no .symtab), so a symbol
# audit there would always read zero symbols and silently pass.
shell-audit: $(SHELL_BIN) $(HOST_CORE_ARCHIVE) $(REF_BIN)
	@! readelf -d $(SHELL_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	  || (echo "musicos-shell links a forbidden library"; readelf -d $(SHELL_BIN) | grep NEEDED; exit 1)
	@if [ -f $(SHELL_DEV_BIN) ]; then \
	  ! readelf -d $(SHELL_DEV_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	    || (echo "$(SHELL_DEV_BIN) links a forbidden library"; exit 1); fi
	@! readelf -d $(REF_BIN) | grep -Eq 'libav|libasound|libsqlite|libtag|libglib|libgio|libgobject' \
	  || (echo "$(REF_BIN) links a forbidden library"; readelf -d $(REF_BIN) | grep NEEDED; exit 1)
	@python3 ../scripts/arch-check.py --only A14
	@echo "shell-audit: OK (no FFmpeg/ALSA/SQLite/TagLib/GLib; A14 shadow symbols green, ui-ref zero-exemption)"

# Only the libraries the shell actually uses.  Listing the media stack
# here would put it in DT_NEEDED even when unused, which the ADR forbids.
SHELL_PKGS     := sdl3 freetype2 glesv2 egl
SHELL_LDLIBS   := $(SAN_LDFLAGS) $(shell pkg-config --libs $(SHELL_PKGS)) \
                  -lz -lpthread -lm

# Frontend supervisor (S91musicos-ui): fork+exec, crash backoff, SIGUSR1
# switch, fallback to the built-in frontend.  Pure libc - no core, no LVGL.
# ---------------------------------------------------------------------------
LAUNCHER_BIN := musicos-launcher

# proc_spawn() lives in the core archive (shared/fsutil.c); linking the archive only
# pulls that member, so the launcher still has no LVGL/audio dependency.
$(LAUNCHER_BIN): tools/launcher/musicos_launcher.c $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE)
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $@ tools/launcher/musicos_launcher.c $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) -lpthread
	@echo "launcher DT_NEEDED:"; readelf -d $@ | grep NEEDED | sed 's/.*\[//;s/\]//' | tr '\n' ' '; echo

launcher: $(LAUNCHER_BIN)

LAUNCHER_DEV_BIN := $(BUILD)/musicos-launcher.arm

launcher-dev: tools/launcher/musicos_launcher.c $(LIBCORE) $(LIBWIRE)
	@mkdir -p $(dir $@)
	$(CROSS_CC) $(CORE_CFLAGS) -O2 -Wall -Wextra -o $(LAUNCHER_DEV_BIN) $< \
	  $(LIBCORE) $(LIBWIRE) -lpthread
	@ls -lh $(LAUNCHER_DEV_BIN)

LAUNCHER_TEST_BIN := launcher_test

# The real hot switch needs both GUI frontends; under SANITIZE only the
# supervisor contract is built (the GUI gate is a display integration test, not
# a sanitizer target), so `make sanitize` does not leave ASan GUI binaries
# behind under the normal target names.
ifdef SANITIZE
LAUNCHER_TEST_GUI_DEPS :=
else
LAUNCHER_TEST_GUI_DEPS := $(SHELL_BIN) $(REF_BIN)
endif

launcher-test: tests/launcher_test.c $(LAUNCHER_BIN) $(DAEMON_BIN) $(MUSICOSD_CTL) \
               $(LAUNCHER_TEST_GUI_DEPS)
	$(HOST_CC) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(LAUNCHER_TEST_BIN) tests/launcher_test.c
	./$(LAUNCHER_TEST_BIN)
	@if [ -z "$(SANITIZE)" ]; then \
	  LAUNCHER=./$(LAUNCHER_BIN) DAEMON=./$(DAEMON_BIN) CTL=./$(MUSICOSD_CTL) \
	    SHELL_BIN=./$(SHELL_BIN) REF_BIN=./$(REF_BIN) \
	    DB=build/dump-fixtures/library.db MUSIC=build/dump-fixtures/Music \
	    ./tests/ref_switch_test.sh; \
	else echo "launcher-test: real shell<->ui-ref hot switch SKIP under SANITIZE"; fi

# Two-process end-to-end: spawn ./musicosd-host on a private socket, drive it
# through the real client library, assert on the JSON, then stop it.
RPC_TEST_BIN := rpc_test

e04-budget-test: $(DAEMON_BIN) $(MUSICOSD_CTL)
	DAEMON=./$(DAEMON_BIN) CTL=./$(MUSICOSD_CTL) \
	  DB=build/dump-fixtures/library.db MUSIC=build/dump-fixtures/Music \
	  ../scripts/e04-budget-test.sh

# ADR-0100 Phase 2a: the CLI keeps the raw METHOD / --events contract that
# launcher-test, shell-render-test and the device scripts use, and adds the
# SDK-backed --status / --watch observers.
ctl-test: $(MUSICOSD_CTL) $(DAEMON_BIN)
	DAEMON=./$(DAEMON_BIN) CTL=./$(MUSICOSD_CTL) \
	  DB=build/dump-fixtures/library.db MUSIC=build/dump-fixtures/Music \
	  ./tests/ctl_smoke_test.sh

# ADR-0100 Phase 0 acceptance gate: the same protocol suite over both
# transports.  AF_UNIX is rpc_server_open() + a connected socket; inproc is
# rpc_server_create() + rpc_server_open_inproc(), where dispatch runs
# synchronously inside rpc_inproc_write().  Both link the daemon's core
# archive, so framing/session_generation/op-ledger code is literally shared.
RPC_INPROC_TEST_BIN := rpc_inproc_test

rpc-inproc-test: tests/rpc_inproc_test.c $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) \
                 $(HOST_BUILD)/daemon/media/taglib_probe.o $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o \
                 $(DAEMON_HOST_SIM)
	$(HOST_CC) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -c tests/rpc_inproc_test.c -o $(HOST_BUILD)/rpc_inproc_test.o
	$(HOST_CXX) -o $(RPC_INPROC_TEST_BIN) $(HOST_BUILD)/rpc_inproc_test.o \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(HOST_LDLIBS)
	./$(RPC_INPROC_TEST_BIN)

rpc-test: rpc-inproc-test tests/rpc_test.c $(CLIENT_CORE_SRCS) tests/raw_client.h \
          $(DAEMON_BIN)
	$(HOST_CC) -O1 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(RPC_TEST_BIN) tests/rpc_test.c $(CLIENT_CORE_SRCS) shared/wire/json.c -lm
	./$(RPC_TEST_BIN)

# ---------------------------------------------------------------------------
# ADR-0100 Phase 1a/1b acceptance gate: one suite, two transports.
#
#  * mf_transport_unix() against the real two-process ./musicosd-host;
#  * musicos_inproc_bridge_open() against an in-process real RpcServer.
# Then byte-level fault injection through mf_transport_fd() (socketpair):
# half-frame short writes, EAGAIN back pressure, a seq gap, heartbeat timeout
# and peer disconnect/recovery.
# ---------------------------------------------------------------------------
MF_TEST_BIN := mf_test

# Replica/LSan gate: 50000 tracks through 30 shadow resyncs with leak detection
# on.  Kept separate because the other host tests intentionally leave process
# globals behind (LVGL/sqlite), so `make sanitize` runs them with
# detect_leaks=0.
mf-leak-test:
	$(MAKE) --no-print-directory SANITIZE=1 mf-test
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
	  UBSAN_OPTIONS=print_stacktrace=1 ./$(MF_TEST_BIN) --replica-stress

mf-test: tests/mf_test.c platform/inproc/inproc_bridge.c platform/inproc/inproc_bridge.h \
         $(HOST_LIBFRONTEND) $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) \
         $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) $(DAEMON_BIN)
	@mkdir -p $(HOST_BUILD)
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c tests/mf_test.c -o $(HOST_BUILD)/mf_test.o
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c platform/inproc/inproc_bridge.c -o $(HOST_BUILD)/inproc_bridge.o
	$(HOST_CXX) -o $(MF_TEST_BIN) $(HOST_BUILD)/mf_test.o \
	  $(HOST_BUILD)/inproc_bridge.o $(HOST_LIBFRONTEND) \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(HOST_LDLIBS)
	./$(MF_TEST_BIN)

# Control-plane JSON codec (ADR-0098 D3): writer, parser, malformed input.
JSON_TEST_BIN := json_test

json-test: tests/json_test.c shared/wire/json.c shared/wire/json.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(JSON_TEST_BIN) tests/json_test.c shared/wire/json.c -lm
	./$(JSON_TEST_BIN)

# PNG container decoder edge cases (truncated chunks, palette depth, dims).
PNG_TEST_BIN := png_test

png-test: tests/png_decode_test.c daemon/core/png_decode.c daemon/core/png_decode.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(PNG_TEST_BIN) tests/png_decode_test.c daemon/core/png_decode.c -lz
	./$(PNG_TEST_BIN)

# Cover-art decode pipeline (ADR-0098 Phase 1): JPEG + PNG + rejection.
ARTWORK_TEST_BIN := artwork_test

artwork-test: tests/artwork_test.c daemon/core/artwork.c daemon/core/artwork.h \
              daemon/core/png_decode.c daemon/core/png_decode.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(ARTWORK_TEST_BIN) tests/artwork_test.c daemon/core/artwork.c daemon/core/png_decode.c \
	  -ljpeg -lz -lm
	./$(ARTWORK_TEST_BIN)

# Declarative settings registry (ADR-0098 Phase 1): keys, types, dispatch.
SETTINGS_TEST_BIN := settings_test

settings-test: tests/settings_registry_test.c daemon/core/settings.c daemon/core/settings.h \
               daemon/core/player.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(SETTINGS_TEST_BIN) tests/settings_registry_test.c daemon/core/settings.c
	./$(SETTINGS_TEST_BIN)

SETTINGS_FEATURES_TEST_BIN := settings_features_test

settings-features-test: tests/settings_features_test.c platform/inproc/inproc_bridge.c platform/inproc/inproc_bridge.h \
                        $(HOST_LIBFRONTEND) $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) \
                        $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM)
	@mkdir -p $(HOST_BUILD)
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c tests/settings_features_test.c -o $(HOST_BUILD)/settings_features_test.o
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c platform/inproc/inproc_bridge.c -o $(HOST_BUILD)/inproc_bridge.o
	$(HOST_CXX) -o $(SETTINGS_FEATURES_TEST_BIN) $(HOST_BUILD)/settings_features_test.o \
	  $(HOST_BUILD)/inproc_bridge.o $(HOST_LIBFRONTEND) \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(HOST_LDLIBS)
	./$(SETTINGS_FEATURES_TEST_BIN)

# The SD card leaves (USB storage, unmount) and returns: rows are kept.
LIBRARY_ROOT_TEST_BIN := library_root_test

library-root-test: tests/library_root_test.c $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) \
                   $(HOST_BUILD)/daemon/media/taglib_probe.o \
                   $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM)
	$(HOST_CC) $(HOST_CORE_CFLAGS) \
	  -c tests/library_root_test.c -o $(HOST_BUILD)/library_root_test.o
	$(HOST_CXX) -o $(LIBRARY_ROOT_TEST_BIN) $(HOST_BUILD)/library_root_test.o \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(HOST_LDLIBS)
	./$(LIBRARY_ROOT_TEST_BIN)

FRONTEND_PREFS_TEST_BIN := frontend_prefs_test

frontend-prefs-test: tests/frontend_prefs_test.c platform/inproc/inproc_bridge.c platform/inproc/inproc_bridge.h \
                     $(HOST_LIBFRONTEND) $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) \
                     $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM)
	@mkdir -p $(HOST_BUILD)
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c tests/frontend_prefs_test.c -o $(HOST_BUILD)/frontend_prefs_test.o
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c platform/inproc/inproc_bridge.c -o $(HOST_BUILD)/inproc_bridge.o
	$(HOST_CXX) -o $(FRONTEND_PREFS_TEST_BIN) $(HOST_BUILD)/frontend_prefs_test.o \
	  $(HOST_BUILD)/inproc_bridge.o $(HOST_LIBFRONTEND) \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(HOST_LDLIBS)
	./$(FRONTEND_PREFS_TEST_BIN)

DSP_SDK_TEST_BIN := dsp_sdk_test

dsp-sdk-test: tests/dsp_sdk_test.c platform/inproc/inproc_bridge.c platform/inproc/inproc_bridge.h \
              $(DSP_REVERB_HOST_BIN) $(HOST_LIBFRONTEND) $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) \
              $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM)
	@mkdir -p $(HOST_BUILD)
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c tests/dsp_sdk_test.c -o $(HOST_BUILD)/dsp_sdk_test.o
	$(HOST_CC) $(HOST_CORE_CFLAGS) -Isdk/include -Ishared/wire/include \
	  -c platform/inproc/inproc_bridge.c -o $(HOST_BUILD)/inproc_bridge.o
	$(HOST_CXX) -o $(DSP_SDK_TEST_BIN) $(HOST_BUILD)/dsp_sdk_test.o \
	  $(HOST_BUILD)/inproc_bridge.o $(HOST_LIBFRONTEND) \
	  $(HOST_BUILD)/daemon/audio/out_sdl_daemon.o $(DAEMON_HOST_SIM) \
	  $(HOST_CORE_ARCHIVE) $(HOST_LIBWIRE) $(HOST_LDLIBS)
	./$(DSP_SDK_TEST_BIN)

tone-test: tests/tone_test.c daemon/media/media.c daemon/media/media.h daemon/media/taglib_probe.h $(HOST_BUILD)/daemon/media/taglib_probe.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST \
	  -I. -o $(TONE_TEST_BIN) tests/tone_test.c daemon/media/media.c $(HOST_BUILD)/daemon/media/taglib_probe.o \
	  -lavformat -lavcodec -lswresample -lavutil -ltag -lunistring -lstdc++ \
	  -lpthread -lm -lz
	./$(TONE_TEST_BIN)

# Host unit test for the visualizer FFT / log-band mapping (no LVGL).
#   make visualizer-test
VISUALIZER_TEST_BIN := visualizer_test

visualizer-test: tests/visualizer_test.c frontends/lvgl/visualizer/spectrum.c frontends/lvgl/visualizer/spectrum.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -I. \
	  -o $(VISUALIZER_TEST_BIN) tests/visualizer_test.c frontends/lvgl/visualizer/spectrum.c -lm
	./$(VISUALIZER_TEST_BIN)

# Host unit test for the EQ display model (no LVGL, no hardware).
#   make eq-test
EQ_TEST_BIN := eq_test

eq-test: tests/eq_test.c shared/wire/eq_math.c shared/wire/eq_math.h daemon/eq/eq_table.c daemon/eq/eq_table.h \
          daemon/eq/eq_backend.c daemon/eq/eq_backend.h shared/eq_profile.c shared/eq_profile.h \
          shared/pathcfg.c shared/pathcfg.h $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -DMUSICOS_HOST -I. \
	  -o $(EQ_TEST_BIN) tests/eq_test.c shared/wire/eq_math.c daemon/eq/eq_table.c \
	  daemon/eq/eq_backend.c shared/eq_profile.c shared/pathcfg.c \
	  $(HOST_BUILD)/shared/log.o $(HOST_BUILD)/shared/fsutil.o -lm
	./$(EQ_TEST_BIN)

# ---------------------------------------------------------------------------
# Host unit test for the deterministic queue shuffle used by the session file
# (seed replay, anchor placement, base-order permutation).  No LVGL.
#   make queue-order-test
# ---------------------------------------------------------------------------
QUEUE_ORDER_TEST_BIN := queue_order_test

queue-order-test: tests/queue_order_test.c daemon/core/queue_order.c daemon/core/queue_order.h
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -I. \
	  -o $(QUEUE_ORDER_TEST_BIN) tests/queue_order_test.c daemon/core/queue_order.c
	./$(QUEUE_ORDER_TEST_BIN)

# Artist lists and artist pages in both groupings, on a made-up library.
#   make artist-list-test
ARTIST_LIST_TEST_BIN := artist_list_test
ARTIST_LIST_TEST_SRCS := frontends/lvgl/browser/artists.c frontends/lvgl/browser/library.c \
                         frontends/lvgl/browser/items.c frontends/lvgl/browser/origin.c \
                         frontends/lvgl/browser/collection.c frontends/lvgl/browser/rows.c \
                         frontends/lvgl/ui/ui_rowmap.c frontends/lvgl/ui/ui_list_row.c \
                         frontends/lvgl/ui/ui_library.c frontends/lvgl/ui/ui_sortname.c \
                         frontends/lvgl/ui/ui_sortname_pinyin.c frontends/lvgl/ui/ui_sortname_jp.c \
                         daemon/core/session_path.c shared/i18n.c shared/fsutil.c shared/log.c

artist-list-test: tests/artist_list_test.c $(ARTIST_LIST_TEST_SRCS) frontends/lvgl/browser/internal.h
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_FRONTEND_INCLUDES) -ffunction-sections -Wl,--gc-sections \
	  -o $(ARTIST_LIST_TEST_BIN) tests/artist_list_test.c $(ARTIST_LIST_TEST_SRCS)
	./$(ARTIST_LIST_TEST_BIN)

# Places of list rows and of the heading at the top:
#   make rowmap-test
ROWMAP_TEST_BIN := rowmap_test

rowmap-test: tests/rowmap_test.c frontends/lvgl/ui/ui_rowmap.c frontends/lvgl/ui/ui_rowmap.h
	$(HOST_CC) -O2 -g -Wall -Wextra -I. -o $(ROWMAP_TEST_BIN) \
	  tests/rowmap_test.c frontends/lvgl/ui/ui_rowmap.c
	./$(ROWMAP_TEST_BIN)

# Library name order and A-Z sections:
#   make sortname-test
SORTNAME_TEST_BIN := sortname_test

SORTNAME_SRCS := frontends/lvgl/ui/ui_sortname.c frontends/lvgl/ui/ui_sortname_pinyin.c \
                 frontends/lvgl/ui/ui_sortname_jp.c

sortname-test: tests/sortname_test.c $(SORTNAME_SRCS) frontends/lvgl/ui/ui_sortname.h frontends/lvgl/ui/ui_sortname_cjk.h
	$(HOST_CC) -O2 -g -Wall -Wextra -I. -o $(SORTNAME_TEST_BIN) \
	  tests/sortname_test.c $(SORTNAME_SRCS)
	./$(SORTNAME_TEST_BIN)

# album.nfo and artist.nfo:
#   make nfo-test
NFO_TEST_BIN := nfo_test

nfo-test: tests/nfo_test.c frontends/lvgl/ui/ui_nfo.c frontends/lvgl/ui/ui_nfo.h
	$(HOST_CC) -O1 -g -Wall -Wextra -fsanitize=address,undefined -D_GNU_SOURCE -I. \
	  -o $(NFO_TEST_BIN) tests/nfo_test.c frontends/lvgl/ui/ui_nfo.c
	./$(NFO_TEST_BIN)

# Main-menu tile order, visibility and stored form:
#   make home-tiles-test
HOME_TILES_TEST_BIN := home_tiles_test

home-tiles-test: tests/home_tiles_test.c frontends/lvgl/page/home_tiles.c frontends/lvgl/page/home_tiles.h
	$(HOST_CC) -O2 -g -Wall -Wextra -I. -o $(HOME_TILES_TEST_BIN) \
	  tests/home_tiles_test.c frontends/lvgl/page/home_tiles.c
	./$(HOME_TILES_TEST_BIN)

# HOLD switch: touch lock and settling, with scripted input.
#   make hold-test
HOLD_TEST_BIN := hold_test

hold-test: tests/hold_test.c frontends/lvgl/app/indev_lvgl.c frontends/lvgl/app/indev_lvgl.h \
           $(HOST_BUILD)/liblvgl.a
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_FRONTEND_INCLUDES) -o $(HOLD_TEST_BIN) tests/hold_test.c \
	  frontends/lvgl/app/indev_lvgl.c $(HOST_BUILD)/liblvgl.a $(shell pkg-config --libs freetype2) -lm -lpthread
	./$(HOLD_TEST_BIN)

# Palette test: accent presets, contrast and theme.conf round trips.
#   make theme-test
THEME_TEST_BIN := theme_test

theme-test: tests/theme_test.c frontends/lvgl/ui/ui_theme.c frontends/lvgl/ui/ui_theme.h \
            $(HOST_BUILD)/shared/fsutil.o $(HOST_BUILD)/shared/log.o
	$(HOST_CC) $(HOST_CFLAGS) -o $(THEME_TEST_BIN) tests/theme_test.c frontends/lvgl/ui/ui_theme.c \
	  $(HOST_BUILD)/shared/fsutil.o $(HOST_BUILD)/shared/log.o -lm
	./$(THEME_TEST_BIN)

# Device-side rate/continuity probe: plays one file through the real engine and
# ALSA backend, prints wall time vs the position ledger.
#   make rate-probe
#   adb push audio_rate_probe /tmp/ && adb shell \
#     'LD_LIBRARY_PATH=/usr/lib:/system/lib /tmp/audio_rate_probe /tmp/test44.wav'
# A 30 s file must take ~30 s and finish at position 30.0; finishing early means
# frames never reached ALSA (the 44.1 kHz short-write bug finished it in 24 s).
RATE_PROBE_BIN := audio_rate_probe

rate-probe:
	$(CROSS_CC) -O2 -g -pthread -I. -I../out/musicos/staging/usr/include \
	  -o $(RATE_PROBE_BIN) scripts/audio_rate_probe.c \
	  daemon/audio/audio.c daemon/audio/audio_policy.c daemon/audio/decoder.c daemon/audio/writer.c daemon/audio/tap.c daemon/audio/volume.c \
	  daemon/audio/volume_cal.c daemon/audio/audio_settings.c daemon/audio/loudness_calc.c daemon/audio/loudness.c \
	  daemon/audio/jack.c daemon/audio/mix.c daemon/audio/sfx.c daemon/audio/out_alsa.c daemon/audio/out_airplay.c \
	  daemon/dsp/dsp_registry.c daemon/dsp/dsp_config.c daemon/dsp/dsp_host.c daemon/dsp/dsp_ipc.c daemon/dsp/dsp_supervisor.c daemon/dsp/dsp_routes.c \
	  shared/wire/sfx_shm.c shared/wire/dsp_shm.c shared/wire/dsp_proto.c shared/wire/json.c shared/wire/json_scan.c \
	  daemon/airplay/backend.c daemon/airplay/ipc.c \
	  daemon/media/media.c shared/pathcfg.c shared/log.c shared/fsutil.c \
	  -L$(STAGING)/usr/lib -lasound -lavformat -lavcodec \
	  -lswresample -lavutil -lsqlite3 -lm -lpthread -lz
	@ls -lh $(RATE_PROBE_BIN)

# Same probe on the desktop against the host ALSA stack.  With the `null` PCM
# it exercises the real format ladder without touching hardware:
#   make rate-probe-host && ./audio_rate_probe_host FILE null
# The [audio] line shows which of S16_LE/S24_LE/S32_LE was selected.
RATE_PROBE_HOST_BIN := audio_rate_probe_host

rate-probe-host:
	$(HOST_CC) -O2 -g -Wall -Wextra -Wno-unused-parameter -I. \
	  -o $(RATE_PROBE_HOST_BIN) scripts/audio_rate_probe.c \
	  daemon/audio/audio.c daemon/audio/audio_policy.c daemon/audio/decoder.c daemon/audio/writer.c daemon/audio/tap.c daemon/audio/volume.c \
	  daemon/audio/volume_cal.c daemon/audio/audio_settings.c daemon/audio/loudness_calc.c daemon/audio/loudness.c \
	  daemon/audio/jack.c daemon/audio/mix.c daemon/audio/sfx.c daemon/audio/out_alsa.c daemon/audio/out_airplay.c \
	  daemon/dsp/dsp_registry.c daemon/dsp/dsp_config.c daemon/dsp/dsp_host.c daemon/dsp/dsp_ipc.c daemon/dsp/dsp_supervisor.c daemon/dsp/dsp_routes.c \
	  shared/wire/sfx_shm.c shared/wire/dsp_shm.c shared/wire/dsp_proto.c shared/wire/json.c shared/wire/json_scan.c \
	  platform/sim/airplay_sim.c \
	  daemon/media/media.c shared/pathcfg.c shared/log.c shared/fsutil.c \
	  -lasound -lavformat -lavcodec -lswresample -lavutil -lsqlite3 -lm -lpthread -lz
	@ls -lh $(RATE_PROBE_HOST_BIN)

# Service-layer dependency files (see the -MMD rule above).  Must stay at the
# end: `-include` expands its argument where it is read, and SVC_OBJS is only
# defined further up.
-include $(SVC_OBJS:.o=.d)

# ---------------------------------------------------------------------------
# Acceptance gate: ASan + UBSan over every host test.
#
#   make sanitize
#
# The objects go to build-host-asan so a normal `make host` tree is untouched.
# ASAN_OPTIONS keeps leak detection off for the tests that intentionally leave
# process-global state behind (LVGL singletons, sqlite handles), but keeps the
# hard errors (use-after-free, double free, UB) fatal.
# ---------------------------------------------------------------------------
HOST_TEST_BINS := $(POWER_TEST_BIN) $(DISPLAY_CONFIG_TEST_BIN) $(OPT_RESET_TEST_BIN) $(JACK_TEST_BIN) \
                  $(AUDIO_TEST_BIN) $(MIX_ENGINE_TEST_BIN) $(SINK_TEST_BIN) \
                  $(VOLUME_TEST_BIN) $(LOUDNESS_TARGET_TEST_BIN) \
                  $(VOLUME_CAL_TEST_BIN) $(TONE_TEST_BIN) $(LOUDNESS_CALC_TEST_BIN) \
                  $(LOUDNESS_TEST_BIN) $(MIX_TEST_BIN) $(AUDIO_POLICY_TEST_BIN) \
                  $(VOLUME_FADER_TEST_BIN) $(VISUALIZER_TEST_BIN) $(EQ_TEST_BIN) \
                  $(QUEUE_ORDER_TEST_BIN) $(ARTIST_LIST_TEST_BIN) $(SORTNAME_TEST_BIN) $(HOME_TILES_TEST_BIN) $(THEME_TEST_BIN) $(SETTINGS_TEST_BIN) $(SETTINGS_FEATURES_TEST_BIN) \
                  $(FRONTEND_PREFS_TEST_BIN) $(LIBRARY_ROOT_TEST_BIN) \
                  $(ARTWORK_TEST_BIN) $(PNG_TEST_BIN) $(JSON_TEST_BIN) \
                  $(RPC_TEST_BIN) $(RPC_INPROC_TEST_BIN) $(MF_TEST_BIN) $(LAUNCHER_TEST_BIN) \
                  $(TAP_TEST_BIN) $(SFX_TEST_BIN) $(DSP_PROTO_TEST_BIN) $(DSP_REVERB_TEST_BIN) $(DSP_HOST_TEST_BIN) $(DSP_SDK_TEST_BIN) $(PLATFORM_TEST_BIN) $(CLASSIC_WHEEL_TEST_BIN)

SAN_TESTS := audio-policy-test power-test display-config-test opt-reset-test jack-test \
             audio-test mix-engine-test sink-test volume-test \
             loudness-target-test volume-cal-test loudness-calc-test \
             loudness-test mix-test volume-fader-test tone-test \
             visualizer-test eq-test queue-order-test artist-list-test rowmap-test sortname-test nfo-test home-tiles-test hold-test theme-test settings-test settings-features-test \
             frontend-prefs-test library-root-test \
             artwork-test png-test json-test rpc-test mf-test launcher-test \
             tap-test sfx-shm-test dsp-proto-test dsp-reverb-test dsp-host-test dsp-sdk-test platform-test classic-wheel-test

SAN_ENV := ASAN_OPTIONS=detect_leaks=0:abort_on_error=0 \
           UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0
SAN_ENV_LEAK := ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
                UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0
SAN_LOGDIR := $(HOST_BUILD)/sanitize-logs

sanitize:
	@mkdir -p $(SAN_LOGDIR); \
	set -e; \
	fail=0; \
	for t in $(SAN_TESTS); do \
		$(SAN_ENV) $(MAKE) --no-print-directory SANITIZE=1 $$t >/dev/null || { echo "BUILD FAIL $$t"; fail=1; }; \
	done; \
	for b in $(HOST_TEST_BINS); do \
		if [ ! -x "$$b" ]; then continue; fi; \
		$(SAN_ENV) ./$$b >$(SAN_LOGDIR)/$$b.log 2>&1 || { \
			echo "RUN FAIL $$b"; grep -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error" $(SAN_LOGDIR)/$$b.log | head -5; fail=1; }; \
		[ $$fail -eq 0 ] || true; \
	done; \
	$(SAN_ENV_LEAK) ./$(MF_TEST_BIN) --replica-stress \
	  >$(SAN_LOGDIR)/mf_test-replica.log 2>&1 || { \
		echo "RUN FAIL mf_test --replica-stress"; \
		grep -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error" \
		  $(SAN_LOGDIR)/mf_test-replica.log | head -5; fail=1; }; \
	[ $$fail -eq 0 ] && echo "sanitize: OK" || { echo "sanitize: FAILED"; exit 1; }
