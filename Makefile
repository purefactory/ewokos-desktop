# desktop (ewokos/projects/nshdesk) — Pure-EwokOS Native Desktop Stack:
#   libs/          Static libraries: protocol, libdesk, libdui (staged into $(SDK_DIR)/{lib,include})
#   drivers/       IPC device drivers (/drivers/* -> /dev/*):
#                    deskd      - Compositor & minimal WM (/drivers/deskd -> /dev/desk)
#                    xdeskd     - XWayland-style /dev/x -> /dev/desk zero-copy bridge
#                    fbdisplayd - Board framebuffer display driver (/drivers/virt/fbdisplayd)
#   (audiod mixer now lives in the EwokOS base system: system/gui/drivers/audiod)
#   sbin/          System daemons & boot supervisors (/sbin/*):
#                    deskhold   - Boot hold & nsh-zygote supervisor (/sbin/deskhold)
#                    deskvncd   - Native RFB/VNC server (/sbin/deskvncd)
#                    cpuboost   - Board CPU frequency boost helper (/sbin/cpuboost)
#   bin/           User CLI tools, media engines & compiler (/bin/*):
#                    ewok       - System control CLI (/bin/ewok)
#                    media      - Subsurface engines (/bin/desk-audio, desk-video, desk-3d)
#                    taskmgr    - Native C Task Manager (/bin/taskmgr)
#                    tcc        - Tiny C Compiler (/bin/tcc + /bin/cc)
#   nsh/           Rust NSH pixel GUI platform, /bin/nsh runtime & precompiler
#   apps/          NSH app packages (/apps/*)
#   etc/           Static /etc/* rootfs configuration (init0.rd, desk.json, desk/*)
#   usr/           Static /usr/* rootfs assets (system/{fonts,wallpapers,logo*.png}, media/*)
#
# Dual-mode build:
#   1. EwokOS subproject mode (inside ewokos/projects/nshdesk, via `make projs nshdesk`):
#      Auto-detects `../make.inc`, inherits ARCH / HW / SDK_DIR / BSP_LFLAGS / toolchain,
#      stages libdesk.a & libdui.a + headers into $(SDK_DIR), and installs the overlay
#      into $(SDK_DIR)/rootfs without clobbering upstream /etc/init.rd or board drivers
#      (pass DESK_TAKEOVER_INIT=1 to make desktop the default boot session).
#   2. Standalone mode (outside ewokos/projects/):
#      Full host tests, cross-compilation, ext3/SD-card image packaging, and QEMU runner.
#
# All build and image artifacts land under build/ (and target/ for Cargo);
# etc/ and usr/ stay pure version-controlled configuration/assets matching EwokOS rootfs.

PROJECT_NAME    := desktop
PROJS_ROOT_DIR  ?= ..

# Auto-detect EwokOS `projects/nshdesk` subproject mode when ../make.inc exists.
# Can also be forced explicitly via `make PROJS_MODE=1 PROJS_ROOT_DIR=/path/to/ewokos/projects`.
ifeq ($(origin PROJS_MODE), undefined)
ifneq ($(wildcard $(PROJS_ROOT_DIR)/make.inc),)
PROJS_MODE      := 1
else
PROJS_MODE      := 0
endif
endif

# Keep host compiler variables independent from EwokOS cross-build `make.rule`
# (which sets CC=aarch64-none-elf-gcc and CFLAGS=-march=armv8-a ...).
HOST_CC         ?= cc
HOST_CFLAGS     ?= -std=c11 -O2 -g
WARN             = -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion \
                   -Wstrict-prototypes -Wmissing-prototypes -Werror

PROTO_DIR        = libs/protocol
PLATFORM_DIR     = libs/platform
LIBDESK_DIR      = libs/libdesk
LIBDUI_DIR       = libs/libdui
LIBSOKOL_DIR     ?= $(if $(and $(filter 1,$(PROJS_MODE)),$(wildcard $(PROJS_ROOT_DIR)/sokol/sources.mk)),$(PROJS_ROOT_DIR)/sokol,$(if $(wildcard libs/libsokol/sources.mk),libs/libsokol,$(PROJS_ROOT_DIR)/sokol))
include $(LIBSOKOL_DIR)/sources.mk

PROTO_INC        = -I$(PROTO_DIR)/include
PLATFORM_INC     = -I$(PLATFORM_DIR)/include
DUI_INC          = -I$(PROTO_DIR)/include -I$(PLATFORM_DIR)/include -I$(LIBDUI_DIR)/include

BUILD            = build
HOST_OUT         = $(BUILD)/host

_EMPTY          :=
_SPACE          := $(_EMPTY) $(_EMPTY)
_COMMA          := ,

# ---------------------------------------------------------------------------
# Subproject (ewokos/projects/nshdesk) vs. Standalone configuration
# ---------------------------------------------------------------------------
ifeq ($(PROJS_MODE),1)
PROJECT_NAME    := nshdesk
include $(PROJS_ROOT_DIR)/make.inc
# system/platform/$(ARCH)/make.rule clears .DEFAULT_GOAL (dep-file hijack guard); restore ours.
.DEFAULT_GOAL   := all

EWOKOS_DIR      := $(abspath $(EWOKOS_ROOT_DIR))
EWOKOS_SDK      := $(abspath $(SDK_DIR))
DESK_TAKEOVER_INIT         ?= 0
DESK_INSTALL_BOARD_DRIVERS ?= 0
DESK_INSTALL_BOARD_CFG     ?= 0

# Map upstream EwokOS HW name to a local board descriptor when available.
ifeq ($(origin BOARD), undefined)
ifeq ($(HW),virt)
BOARD           := virt
else ifeq ($(HW),raspix)
BOARD           := raspi-zero2w
else
BOARD           := $(HW)
endif
endif

else
# Standalone mode: auto-detect EwokOS root whether sitting inside
# ewokos/{system,projects}/* (../..) or alongside it as a sibling repo (../ewokos).
BOARD           ?= virt
DESK_TAKEOVER_INIT         ?= 1
DESK_INSTALL_BOARD_DRIVERS ?= 1
DESK_INSTALL_BOARD_CFG     ?= 1
ifeq ($(origin EWOKOS_DIR), undefined)
ifneq ($(wildcard ../../system/basic ../../kernel),)
EWOKOS_DIR      := ../..
else
EWOKOS_DIR      := ../ewokos
endif
endif
EWOKOS_DIR      := $(abspath $(EWOKOS_DIR))
endif

# Auto-detect companion NSH checkout (third_party/nsh submodule, sibling ../nsh, or ../../../nsh).
ifeq ($(origin NSH_DIR), undefined)
ifneq ($(wildcard third_party/nsh/Cargo.toml),)
NSH_DIR         := third_party/nsh
else ifneq ($(wildcard ../nsh/Cargo.toml),)
NSH_DIR         := ../nsh
else ifneq ($(wildcard ../../../nsh/Cargo.toml),)
NSH_DIR         := ../../../nsh
else
NSH_DIR         := third_party/nsh
endif
endif
NSH_DIR         := $(abspath $(NSH_DIR))

# ---------------------------------------------------------------------------
# Pluggable hardware board selection (boards/<board>/board.mk, or generic HW
# fallback in PROJS_MODE so any EwokOS machine builds out of the box)
# ---------------------------------------------------------------------------
BOARD_MK        := boards/$(BOARD)/board.mk
ifneq ($(wildcard $(BOARD_MK)),)
include $(BOARD_MK)
else ifeq ($(PROJS_MODE),1)
BOARD_NAME            = EwokOS $(HW) ($(ARCH))
BOARD_ARCH            = $(ARCH)
BOARD_EWOKOS_HW       = $(HW)
BOARD_EWOKOS_DIR      = $(EWOKOS_DIR)/hardwares/$(HW)
BOARD_EWOKOS_SDK      = $(SDK_DIR)
BOARD_BASE_ROOTFS_DIR = $(SDK_DIR)/rootfs
BOARD_BASE_ROOTFS_IMG =
BOARD_BSP_LIBS        = $(if $(strip $(BSP_LFLAGS)),$(strip $(BSP_LFLAGS)),-lbsp)
BOARD_TCC_BSP_LIBS    = $(subst $(_SPACE),$(_COMMA),$(patsubst -l%,"%",$(filter -l%,$(BOARD_BSP_LIBS))))
BOARD_EXTRA_BINS      =
BOARD_INIT_RD         = etc/init0.rd
BOARD_DISPLAY_JSON    = etc/display.json
BOARD_OVERLAY_DIR     =
else
$(error Unknown BOARD='$(BOARD)' (missing $(BOARD_MK)). Available boards: $(patsubst boards/%/board.mk,%,$(wildcard boards/*/board.mk)))
endif

# In PROJS_MODE, always honor upstream make.inc's ARCH / HW / SDK_DIR / BSP_LFLAGS.
ifeq ($(PROJS_MODE),1)
BOARD_ARCH           := $(ARCH)
BOARD_EWOKOS_HW      := $(HW)
BOARD_EWOKOS_SDK     := $(SDK_DIR)
ifneq ($(strip $(BSP_LFLAGS)),)
BOARD_BSP_LIBS       := $(strip $(BSP_LFLAGS))
BOARD_TCC_BSP_LIBS   := $(subst $(_SPACE),$(_COMMA),$(patsubst -l%,"%",$(filter -l%,$(BOARD_BSP_LIBS))))
endif
endif

# Machine-local persistent root staging: `<machine>/system/build_$(ARCH)`, the
# FINAL_DIR of the machine's system/Makefile (e.g.
# hardwares/qcom/8gen3/system/build_aarch64, porting.qemu/system/build_aarch64).
# The machine's `make final` merges BUILD_DIR/rootfs into this tree, so EwokOS
# subproject mode stages desktop straight into it (no intermediate rootfs).
ifneq ($(strip $(MACHINE_MAKE_INC)),)
HW_SYS_BUILD_DIR = $(dir $(MACHINE_MAKE_INC))build_$(BOARD_ARCH)
else ifneq ($(strip $(BOARD_EWOKOS_DIR)),)
HW_SYS_BUILD_DIR = $(BOARD_EWOKOS_DIR)/system/build_$(BOARD_ARCH)
endif
ifeq ($(PROJS_MODE),1)
TARGET_DIR      ?= $(HW_SYS_BUILD_DIR)
endif

BOARD_OS             ?= ewokos
BOARD_ARCH           ?= aarch64
BOARD_ROOTFS_SIZE    ?= 1024M
BOARD_IMAGE_FORMAT   ?= rootfs-ext3
BOARD_BOOTFS_SIZE_MB ?= 128
BOARD_BOOTFS_LABEL   ?= bootfs
BOARD_LOCAL_OVERLAY  := boards/$(BOARD)/overlay.local

LINUX_ZIG_TARGET     ?= $(BOARD_ARCH)-linux-musl
LINUX_OUT             = $(BUILD)/linux/$(BOARD_ARCH)
ZIG                  ?= $(shell command -v zig 2>/dev/null || ([ -x /opt/homebrew/bin/zig ] && echo /opt/homebrew/bin/zig) || echo zig)

# Keep default BOARD=virt paths 100% backward-compatible; isolate all other
# boards under build/{ewokos,deploy}/$(BOARD)/ so cross-board builds never collide.
ifeq ($(BOARD),virt)
EWOK_OUT    = $(BUILD)/ewokos/$(BOARD_ARCH)
DEPLOY_OUT  = $(BUILD)/deploy
else
EWOK_OUT    = $(BUILD)/ewokos/$(BOARD)
DEPLOY_OUT  = $(BUILD)/deploy/$(BOARD)
endif

OVERLAY     = $(DEPLOY_OUT)/rootfs_overlay
STAGE       = $(DEPLOY_OUT)/rootfs_stage
BASE_ROOTFS = $(DEPLOY_OUT)/base_rootfs
BINS_STAMP  = $(DEPLOY_OUT)/.bins.stamp
DISK_IMG    = $(DEPLOY_OUT)/root_$(BOARD_ARCH)-desk.img
SDCARD_IMG  = $(DEPLOY_OUT)/$(PROJECT_NAME)-$(BOARD)-sdcard.img

OBJS        = $(HOST_OUT)/desk_geometry.o $(HOST_OUT)/desk_protocol.o
TESTS       = $(HOST_OUT)/test_geometry $(HOST_OUT)/test_protocol \
              $(HOST_OUT)/test_theme $(HOST_OUT)/test_theme_tokens \
              $(HOST_OUT)/test_widget $(HOST_OUT)/test_deskd_core \
              $(HOST_OUT)/test_ewok_cli $(HOST_OUT)/test_posix_transport \
              $(HOST_OUT)/test_desk_mt $(HOST_OUT)/test_deskvncd \
              $(HOST_OUT)/test_os_bridge_posix $(HOST_OUT)/test_sokol

.PHONY: help boards all proj-install test check check-fonts check-qemu check-collisions \
        platform-test registry nsh-patches check-nsh-patches \
        ewokos-base ewokos nsh-native deploy-rootfs install-sdk install-rootfs \
        rust-sdk-test rust-apps-linux rust-apps-ewokos \
        linux linux-nsh linux-rootfs linux-tarball \
        deploy-image deploy-apps sdcard-image flash run verify clean distclean

help:
	@echo "$(PROJECT_NAME) targets (PROJS_MODE=$(PROJS_MODE), BOARD=$(BOARD) — $(BOARD_NAME)):"
	@echo "  make boards          List available hardware boards under boards/"
	@echo "  make test            Run C unit tests (geometry, protocol, dui_draw, theme)"
	@echo "  make check           Compile C unit tests with strict -Werror"
	@echo "  make check-fonts     Validate etc/desk/fonts.json against usr/ & base rootfs"
	@echo "  make check-collisions Verify no /bin, /sbin, /drivers, /apps entry collides with EwokOS"
	@echo "  make nsh-patches     Apply patches/nsh/*.patch onto $(NSH_DIR) (idempotent)"
	@echo "  make platform-test   Run cargo test for nsh-platform-ewokos (GUI pipeline)"
	@echo "  make ewokos-base     Build upstream EwokOS kernel + system + SDK for BOARD=$(BOARD)"
	@echo "  make ewokos          Cross-compile EwokOS $(BOARD_ARCH) binaries for BOARD=$(BOARD) -> $(EWOK_OUT)"
	@echo "  make nsh-native      Force-rebuild unified pure-EwokOS /bin/nsh runtime"
	@echo "  make BOARD=linux-unkernel linux         Cross-compile static ARM64 Linux binaries -> $(LINUX_OUT)"
	@echo "  make BOARD=linux-unkernel linux-rootfs  Stage complete Linux/Unkernel desktop rootfs overlay"
	@echo "  make BOARD=linux-unkernel linux-tarball Package Linux/Unkernel desktop overlay tarball"
	@echo "  make install-sdk     Stage libdesk.a, libdui.a & headers into SDK_DIR=$(EWOKOS_SDK)"
	@echo "  make install-rootfs TARGET_DIR=...  Install overlay into an EwokOS rootfs (DESK_TAKEOVER_INIT=$(DESK_TAKEOVER_INIT))"
	@echo "  make deploy-image    Build/update EwokOS ext3 rootfs image -> $(DISK_IMG)"
	@echo "  make sdcard-image    Build bootable MBR SD-card image (FAT32+ext3) -> $(SDCARD_IMG)"
	@echo "  make flash SD_DISK=/dev/diskN  Flash $(SDCARD_IMG) to removable SD card"
	@echo "  make deploy-apps     Instant in-place sync of apps/ and configs into $(DISK_IMG)"
	@echo "  make verify          Run test + check-fonts + check-qemu + check-collisions + platform-test + ewokos"
	@echo "  make run             Boot EwokOS in QEMU (BOARD=virt, uses $(DISK_IMG))"
	@echo "  make clean           Remove build/ (and staged SDK/rootfs entries in PROJS_MODE=1)"
	@echo "  make distclean       Remove build/ and Rust target/"

boards:
	@echo "Available boards (use BOARD=<name>):"
	@for mk in boards/*/board.mk; do \
		b=$$(basename $$(dirname "$$mk")); \
		name=$$(sed -n 's/^BOARD_NAME[[:space:]]*=[[:space:]]*//p' "$$mk" | head -n1); \
		fmt=$$(sed -n 's/^BOARD_IMAGE_FORMAT[[:space:]]*=[[:space:]]*//p' "$$mk" | head -n1); \
		printf "  %-16s %-12s %s\n" "$$b" "[$$fmt]" "$$name"; \
	done

# Default target:
# - In EwokOS subproject mode (`make projs nshdesk`), build & stage into $(SDK_DIR) + $(SDK_DIR)/rootfs.
#   Gracefully skips on non-aarch64 architectures or hosts missing third_party/nsh / Rust >= 1.97 /
#   aarch64-unknown-linux-musl so multi-arch `make projs` never breaks for other EwokOS developers
#   (pass NSHDESK_STRICT=1 to fail hard instead of skipping).
# - In standalone mode, build host protocol objects as before.
NSHDESK_STRICT ?= 0
ifeq ($(PROJS_MODE),1)
all:
	@skip_reason=""; \
	if [ "$(ARCH)" != "aarch64" ]; then \
		skip_reason="requires ARCH=aarch64 (current ARCH=$(ARCH))"; \
	elif [ ! -f "$(NSH_DIR)/Cargo.toml" ]; then \
		skip_reason="third_party/nsh submodule not initialized (run: git submodule update --init --recursive)"; \
	elif ! command -v $(CARGO) >/dev/null 2>&1 || ! command -v rustc >/dev/null 2>&1; then \
		skip_reason="Rust toolchain (cargo/rustc >= 1.97) not found on PATH"; \
	elif ! rustc --version | awk '{ split($$2, v, "."); exit !((v[1]+0 > 1) || (v[1]+0 == 1 && v[2]+0 >= 97)) }'; then \
		skip_reason="requires rustc >= 1.97 (found $$(rustc --version))"; \
	elif [ ! -d "$$(rustc --print sysroot)/lib/rustlib/aarch64-unknown-linux-musl" ]; then \
		skip_reason="Rust target aarch64-unknown-linux-musl not installed (run: rustup target add aarch64-unknown-linux-musl)"; \
	fi; \
	if [ -n "$$skip_reason" ]; then \
		if [ "$(NSHDESK_STRICT)" = "1" ]; then \
			echo "[$(PROJECT_NAME)] ERROR: $$skip_reason" >&2; exit 1; \
		fi; \
		echo "[$(PROJECT_NAME)] skipping: $$skip_reason"; \
	else \
		$(MAKE) proj-install; \
	fi
else
all: $(OBJS)
endif

proj-install: install-sdk install-rootfs
	@echo "[$(PROJECT_NAME)] staged SDK ($(EWOKOS_SDK)) and rootfs ($(TARGET_DIR)) for ARCH=$(BOARD_ARCH) HW=$(BOARD_EWOKOS_HW)"

$(HOST_OUT):
	mkdir -p $(HOST_OUT)

$(HOST_OUT)/desk_%.o: $(PROTO_DIR)/src/desk_%.c $(PROTO_DIR)/include/desk/*.h | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) $(PROTO_INC) -c $< -o $@

$(HOST_OUT)/test_geometry: tests/test_geometry.c $(HOST_OUT)/desk_geometry.o | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) $(PROTO_INC) tests/test_geometry.c $(HOST_OUT)/desk_geometry.o -o $@

$(HOST_OUT)/test_protocol: tests/test_protocol.c $(OBJS) | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) $(PROTO_INC) tests/test_protocol.c $(OBJS) -o $@

$(HOST_OUT)/dui_draw.o: $(LIBDUI_DIR)/src/dui_draw.c $(LIBDUI_DIR)/include/dui/dui_draw.h $(PROTO_DIR)/include/desk/theme.h | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) -c $< -o $@

$(HOST_OUT)/test_theme: tests/test_theme.c $(HOST_OUT)/dui_draw.o | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) tests/test_theme.c $(HOST_OUT)/dui_draw.o -lm -o $@

$(HOST_OUT)/dui_theme.o: $(LIBDUI_DIR)/src/dui_theme.c $(LIBDUI_DIR)/include/dui/theme.h $(LIBDUI_DIR)/include/dui/font.h | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) -Wno-sign-conversion -DDUID_HOST=1 $(DUI_INC) -c $< -o $@

$(HOST_OUT)/test_theme_tokens: tests/test_theme_tokens.c $(HOST_OUT)/dui_theme.o | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) -Wno-sign-conversion $(DUI_INC) tests/test_theme_tokens.c $(HOST_OUT)/dui_theme.o -o $@

$(HOST_OUT)/desk_widget.o: drivers/deskd/desk_widget.c drivers/deskd/desk_widget.h $(LIBDUI_DIR)/include/dui/dui_draw.h $(PROTO_DIR)/include/desk/theme.h | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) -Idrivers/deskd -c $< -o $@

$(HOST_OUT)/test_widget: tests/test_widget.c $(HOST_OUT)/desk_widget.o $(HOST_OUT)/dui_draw.o | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) -Idrivers/deskd tests/test_widget.c $(HOST_OUT)/desk_widget.o $(HOST_OUT)/dui_draw.o -lm -o $@

$(HOST_OUT)/desk_ring.o: drivers/deskd/desk_ring.c drivers/deskd/desk_ring.h $(PROTO_DIR)/include/desk/*.h | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) $(PROTO_INC) -Idrivers/deskd -c $< -o $@

$(HOST_OUT)/desk_policy.o: drivers/deskd/desk_policy.c drivers/deskd/desk_policy.h $(PROTO_DIR)/include/desk/*.h | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) $(PROTO_INC) -Idrivers/deskd -c $< -o $@

$(HOST_OUT)/test_deskd_core: tests/test_deskd_core.c $(HOST_OUT)/desk_ring.o $(HOST_OUT)/desk_policy.o $(OBJS) | $(HOST_OUT)
	$(HOST_CC) $(HOST_CFLAGS) $(WARN) $(PROTO_INC) -Idrivers/deskd tests/test_deskd_core.c $(HOST_OUT)/desk_ring.o $(HOST_OUT)/desk_policy.o $(OBJS) -o $@

EWOK_CLI_HOST_SRCS = $(filter-out bin/ewok/main.c,$(wildcard bin/ewok/*.c))
$(HOST_OUT)/test_ewok_cli: tests/test_ewok_cli.c $(EWOK_CLI_HOST_SRCS) bin/ewok/ewok.h bin/ewok/jdom.h | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -Werror -Ibin/ewok tests/test_ewok_cli.c $(EWOK_CLI_HOST_SRCS) -lz -o $@

HOST_POSIX_INC = -I$(PROTO_DIR)/include -I$(PROTO_DIR)/include/desk -I$(PLATFORM_DIR)/include -I$(LIBDESK_DIR)/include -I$(LIBDUI_DIR)/include
# Headers are prerequisites too: a header-only edit must not leave a stale binary.
HOST_DESKD_HDRS = $(wildcard $(PROTO_DIR)/include/desk/*.h $(PLATFORM_DIR)/include/desk_os/*.h \
                  $(LIBDESK_DIR)/include/desk/*.h $(LIBDESK_DIR)/src/*.h \
                  $(LIBDUI_DIR)/include/dui/*.h $(LIBDUI_DIR)/src/*.h \
                  drivers/deskd/*.h drivers/deskd/backends/*.h)
$(HOST_OUT)/deskd_host $(HOST_OUT)/test_posix_transport $(HOST_OUT)/test_desk_mt: $(HOST_DESKD_HDRS)

$(HOST_OUT)/test_desk_mt: tests/test_desk_mt.c drivers/deskd/desk_mt.c $(PLATFORM_DIR)/src/posix/platform_posix.c | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra $(HOST_POSIX_INC) -Idrivers/deskd $(filter %.c,$^) -lpthread -o $@

$(HOST_OUT)/test_deskvncd: tests/test_deskvncd.c sbin/deskvncd/deskvncd.c tests/shim/ewoksys/klog.h $(HOST_DESKD_HDRS) | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-function -Itests/shim $(HOST_POSIX_INC) $< -lpthread -lz -o $@

$(HOST_OUT)/test_os_bridge_posix: tests/test_os_bridge_posix.c nsh/runtime/os_abi/posix/os_bridge_posix.c nsh/runtime/os_abi/posix/term_bridge_posix.c $(PLATFORM_DIR)/src/posix/platform_posix.c | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra $(HOST_POSIX_INC) $(filter %.c,$^) -lpthread -lm -o $@

$(HOST_OUT)/deskd_host: $(wildcard $(PROTO_DIR)/src/*.c) $(wildcard $(PLATFORM_DIR)/src/posix/*.c) $(wildcard $(LIBDUI_DIR)/src/*.c) $(wildcard $(LIBDUI_DIR)/src/posix/*.c) $(wildcard drivers/deskd/*.c) $(wildcard drivers/deskd/backends/linux/*.c) | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare $(HOST_POSIX_INC) -Idrivers/deskd $(filter %.c,$^) -lpthread -lm -o $@

$(HOST_OUT)/test_posix_transport: tests/test_posix_transport.c $(wildcard $(PROTO_DIR)/src/*.c) $(wildcard $(PLATFORM_DIR)/src/posix/*.c) $(LIBDESK_DIR)/src/client.c $(LIBDESK_DIR)/src/posix/transport_posix.c $(LIBDUI_DIR)/src/dui_draw.c $(LIBDUI_DIR)/src/dui_font.c $(LIBDUI_DIR)/src/posix/dui_font_posix.c $(HOST_OUT)/deskd_host | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare $(HOST_POSIX_INC) $(filter %.c,$^) -lpthread -lm -o $@

include $(LIBSOKOL_DIR)/host.mk

$(HOST_OUT)/desk-sokol3d-gpu: bin/media/desk_sokol3d.c bin/media/ewok_pcm.h bin/media/sokol_three_shm.h $(GPU_HOST_SRCS) $(LIBSOKOL_HDRS) $(GPU_HOST_LIB) \
        $(wildcard $(PROTO_DIR)/src/*.c $(PLATFORM_DIR)/src/posix/*.c) $(LIBDESK_DIR)/src/client.c $(LIBDESK_DIR)/src/posix/transport_posix.c | $(HOST_OUT)
	$(HOST_CC) -std=gnu11 -O2 $(HOST_POSIX_INC) -Ibin/media $(GPU_CFLAGS) $(filter %.c %.o,$^) \
		$(GPU_HOST_LIB) $(GPU_HOST_LINK) -lpthread -lm -o $@

test: $(TESTS) test-sokol-native
	./$(HOST_OUT)/test_geometry
	./$(HOST_OUT)/test_protocol
	./$(HOST_OUT)/test_theme
	./$(HOST_OUT)/test_theme_tokens
	./$(HOST_OUT)/test_widget
	./$(HOST_OUT)/test_deskd_core
	./$(HOST_OUT)/test_ewok_cli
	./$(HOST_OUT)/test_desk_mt
	./$(HOST_OUT)/test_deskvncd
	./$(HOST_OUT)/test_os_bridge_posix
	./$(HOST_OUT)/test_posix_transport ./$(HOST_OUT)/deskd_host
	./$(HOST_OUT)/test_sokol

check: $(TESTS)
	@echo "strict-warning build OK"

check-fonts:
	python3 scripts/check-fonts.py

check-qemu:
	bash -n scripts/run-qemu.sh
	@grep -q '^COCOA="cocoa,show-cursor=on,zoom-to-fit=on"' scripts/run-qemu.sh || { \
		echo "ERROR: scripts/run-qemu.sh must keep zoom-to-fit=on in COCOA to prevent macOS fullscreen double-menubar bug"; \
		exit 1; \
	}
	@grep -q 'DYLD_INSERT_LIBRARIES' scripts/run-qemu.sh || { \
		echo "ERROR: scripts/run-qemu.sh must load libqemu_cocoa_fix.dylib on macOS"; \
		exit 1; \
	}
	@if [ "$$(uname -s)" = "Darwin" ]; then \
		mkdir -p $(HOST_OUT); \
		clang -shared -fobjc-arc -Wall -Wextra -Werror -framework Cocoa \
			scripts/qemu_cocoa_fix.m -o $(HOST_OUT)/libqemu_cocoa_fix.dylib; \
	fi
	@echo "qemu-cocoa: OK (zoom-to-fit=on + libqemu_cocoa_fix.dylib)"

clean:
	rm -rf $(BUILD) $(ALL_ARCH_DIRS)
ifeq ($(PROJS_MODE),1)
	rm -f $(EWOKOS_SDK)/lib/libplatform.a $(EWOKOS_SDK)/lib/libdesk.a $(EWOKOS_SDK)/lib/libdui.a
	rm -rf $(EWOKOS_SDK)/include/desk_os $(EWOKOS_SDK)/include/desk $(EWOKOS_SDK)/include/dui
	rm -f $(EWOKOS_SDK)/include/dui.h
	@if [ -n "$(TARGET_DIR)" ] && [ -d "$(TARGET_DIR)" ]; then \
		rm -f $(addprefix $(TARGET_DIR)/drivers/,$(EWOK_DRIVER_BINS)) \
		      $(addprefix $(TARGET_DIR)/sbin/,$(EWOK_SBIN_BINS)) \
		      $(addprefix $(TARGET_DIR)/bin/,$(EWOK_BIN_BINS) $(EWOK_CLI_ALIASES) cc); \
		rm -rf $(TARGET_DIR)/etc/desk $(TARGET_DIR)/etc/desk.json \
		       $(TARGET_DIR)/usr/lib/tcc \
		       $(TARGET_DIR)/apps/shared \
		       $(addprefix $(TARGET_DIR)/apps/,$(NSH_APPS)); \
	fi
endif

distclean: clean
	rm -rf target

# ---------------------------------------------------------------------------
# Upstream NSH patch sync & Rust platform GUI pipeline tests (platform/)
# ---------------------------------------------------------------------------
CARGO ?= cargo

NSH_PATCHES_STAMP := $(BUILD)/.nsh-patches.stamp

$(NSH_PATCHES_STAMP): scripts/sync-nsh-patches.sh $(wildcard patches/nsh/*.patch)
	@mkdir -p $(BUILD)
	NSH_DIR="$(NSH_DIR)" ./scripts/sync-nsh-patches.sh
	@touch $@

nsh-patches:
	@mkdir -p $(BUILD)
	NSH_DIR="$(NSH_DIR)" ./scripts/sync-nsh-patches.sh
	@touch $(NSH_PATCHES_STAMP)

check-nsh-patches:
	NSH_DIR="$(NSH_DIR)" ./scripts/sync-nsh-patches.sh --check

platform-test: $(NSH_PATCHES_STAMP)
	$(CARGO) test -p nsh-platform-ewokos
	$(CARGO) test -p nsh-ewokos-runtime --lib

# ---------------------------------------------------------------------------
# EwokOS cross build (driven by boards/$(BOARD)/board.mk)
# ---------------------------------------------------------------------------
# Point EWOKOS_DIR at your local EwokOS checkout (defaults to sibling ../ewokos).
# Point EWOK_TC at the bin/ directory of arm-gnu-toolchain (aarch64-none-elf),
# or put aarch64-none-elf-gcc on your PATH.
EWOKOS_SDK  ?= $(BOARD_EWOKOS_SDK)
EWOKOS_SDK  := $(abspath $(EWOKOS_SDK))
EWOK_TC     ?= $(patsubst %/,%,$(dir $(shell command -v aarch64-none-elf-gcc 2>/dev/null)))
EWOK_CC     ?= $(if $(EWOK_TC),$(EWOK_TC)/aarch64-none-elf-gcc,aarch64-none-elf-gcc)
EWOK_LD     ?= $(if $(EWOK_TC),$(EWOK_TC)/aarch64-none-elf-ld,aarch64-none-elf-ld)
EWOK_AR     ?= $(if $(EWOK_TC),$(EWOK_TC)/aarch64-none-elf-ar,aarch64-none-elf-ar)
EWOK_OBJ     = $(EWOK_OUT)/obj
# Project headers must precede $(EWOKOS_SDK)/include: the SDK holds a staged
# snapshot (install-sdk) that goes stale when protocol/dui headers evolve.
EWOK_INC     = -I$(PROTO_DIR)/include -I$(PROTO_DIR)/include/desk \
               -I$(PLATFORM_DIR)/include \
               -I$(LIBDESK_DIR)/include -I$(LIBDUI_DIR)/include \
               $(SOKOL_INC) \
               -I$(EWOKOS_SDK)/include
EWOK_CFLAGS  = -march=armv8-a -Wall -Wextra -fPIC \
	-fno-builtin-memcpy -fno-builtin-memmove -fno-builtin-memset \
	-Wno-unused-parameter -Wno-incompatible-pointer-types \
	-Wno-int-conversion -Wno-implicit-function-declaration \
	-mno-outline-atomics -std=gnu11 -D__ewokos__=1 -DDESK_OS_EWOKOS=1 -DARCH_BOOST -O3 \
	$(BOARD_CFLAGS) $(EWOK_INC)
EWOK_LDLIB      = -L$(EWOKOS_SDK)/lib
EWOK_LIBGCC     = $(shell $(EWOK_CC) -print-libgcc-file-name)
EWOK_LIBC       = --start-group -lewoksys -lc -lgloss -lopenlibm --end-group
EWOK_GRAPH_LIBS = -ldisplayman -ldisplay -lgraph -lfont -lfreetype -liconbuf \
	-lg2dclient -lpng -ljpeg -lgif -ltga -lsvg -lz -lopenlibm -lkeyb -lmouse \
	$(BOARD_BSP_LIBS) -ltinyjson

HOST_RF_IMG ?= $(BOARD_BASE_ROOTFS_IMG)
HOST_RF_IMG := $(if $(HOST_RF_IMG),$(abspath $(HOST_RF_IMG)),)
BASE_RF_DIR := $(if $(BOARD_BASE_ROOTFS_DIR),$(abspath $(BOARD_BASE_ROOTFS_DIR)),)
E2FSPROGS   ?= $(shell for d in /opt/homebrew/opt/e2fsprogs/sbin /usr/local/opt/e2fsprogs/sbin /sbin /usr/sbin; do [ -x "$$d/debugfs" ] && { echo "$$d"; break; }; done)

export BOARD EWOKOS_DIR EWOKOS_SDK HOST_RF_IMG EWOK_TC E2FSPROGS BOARD_BSP_LIBS EWOK_OUT BOARD_INIT_RD BOARD_DISPLAY_JSON

# Build upstream EwokOS kernel + system + SDK for the selected board (read-only on upstream sources).
ewokos-base:
	@if [ ! -d "$(BOARD_EWOKOS_DIR)/system" ]; then \
		echo "ERROR: upstream board dir not found: $(BOARD_EWOKOS_DIR)" >&2; \
		echo "Hint: run 'git -C $(EWOKOS_DIR) submodule update --init hardwares'" >&2; \
		exit 1; \
	fi
	$(MAKE) -C "$(BOARD_EWOKOS_DIR)/kernel" ewokos="$(EWOKOS_DIR)"
	$(MAKE) -C "$(BOARD_EWOKOS_DIR)/system" ewokos="$(EWOKOS_DIR)" x

# Every C source compiles to $(EWOK_OBJ)/<same path>.o; a component is the
# objects of its directory, so adding a .c file needs no Makefile edit.
ewok_objs = $(patsubst %.c,$(EWOK_OBJ)/%.o,$(wildcard $(1)/*.c))

PROTO_OBJS    = $(call ewok_objs,$(PROTO_DIR)/src)
PLATFORM_OBJS = $(call ewok_objs,$(PLATFORM_DIR)/src/ewokos)
LIBDESK_OBJS  = $(call ewok_objs,$(LIBDESK_DIR)/src) $(call ewok_objs,$(LIBDESK_DIR)/src/ewokos)
LIBDUI_OBJS   = $(call ewok_objs,$(LIBDUI_DIR)/src) $(call ewok_objs,$(LIBDUI_DIR)/src/ewokos)
# In projects/ the sibling project owns its SDK artifacts. Standalone builds
# still work from either source location, without a preinstalled library.
ifeq ($(PROJS_MODE):$(abspath $(LIBSOKOL_DIR)),1:$(abspath $(PROJS_ROOT_DIR)/sokol))
EWOK_SOKOL_LIB = $(EWOKOS_SDK)/lib/libsokol.a
else
LIBSOKOL_OBJS = $(patsubst src/%.c,$(EWOK_OBJ)/sokol/%.o,$(SOKOL_CORE))
EWOK_SOKOL_LIB = $(EWOK_OUT)/libsokol.a
endif
DESKD_OBJS    = $(call ewok_objs,drivers/deskd) $(call ewok_objs,drivers/deskd/backends/ewokos)

EWOK_HEADERS = $(wildcard $(PROTO_DIR)/include/desk/*.h \
	$(PLATFORM_DIR)/include/desk_os/*.h \
	$(LIBDESK_DIR)/include/desk/*.h $(LIBDESK_DIR)/src/*.h \
	$(LIBDUI_DIR)/include/*.h $(LIBDUI_DIR)/include/dui/*.h $(LIBDUI_DIR)/src/*.h \
	$(LIBSOKOL_DIR)/include/sokol/*.h $(LIBSOKOL_DIR)/src/backends/*.h \
	drivers/deskd/*.h drivers/deskd/backends/*.h drivers/xdeskd/*.h bin/media/*.h bin/ewok/*.h)

$(EWOK_OBJ)/%.o: %.c $(EWOK_HEADERS)
	@mkdir -p $(dir $@)
	$(EWOK_CC) $(EWOK_CFLAGS) $(SOKOL_BACKEND_FLAGS) -c $< -o $@

$(EWOK_OUT):
	mkdir -p $(EWOK_OUT)

$(EWOK_OUT)/libplatform.a: $(PLATFORM_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^

$(EWOK_OUT)/libdesk.a: $(PROTO_OBJS) $(LIBDESK_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^

$(EWOK_OUT)/libdui.a: $(LIBDUI_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^

ifdef LIBSOKOL_OBJS
$(EWOK_OBJ)/sokol/%.o: $(LIBSOKOL_DIR)/src/%.c $(LIBSOKOL_HDRS) $(LIBSOKOL_DIR)/sources.mk
	@mkdir -p $(@D)
	$(EWOK_CC) $(EWOK_CFLAGS) $(SOKOL_BACKEND_FLAGS) -c $< -o $@

$(EWOK_OUT)/libsokol.a: $(LIBSOKOL_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^
endif

EWOK_LINK = $(EWOK_LD) -Ttext=100

$(EWOK_OUT)/deskd: $(DESKD_OBJS) $(PROTO_OBJS) $(EWOK_OUT)/libdui.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

ifeq ($(BOARD_EWOKOS_HW),raspix)
$(EWOK_OUT)/fbdisplayd: scripts/build-raspix-fbdisplayd.sh | $(EWOK_OUT)
	EWOKOS_DIR="$(EWOKOS_DIR)" EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" EWOK_CC="$(EWOK_CC)" EWOK_LD="$(EWOK_LD)" ./scripts/build-raspix-fbdisplayd.sh

$(EWOK_OUT)/hdmi_soundd: scripts/build-raspix-hdmi-soundd.sh | $(EWOK_OUT)
	EWOKOS_DIR="$(EWOKOS_DIR)" EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" EWOK_CC="$(EWOK_CC)" EWOK_LD="$(EWOK_LD)" ./scripts/build-raspix-hdmi-soundd.sh
else
$(EWOK_OUT)/fbdisplayd: $(call ewok_objs,drivers/fbdisplayd) | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)
endif

$(EWOK_OUT)/wland: scripts/build-raspix-wland.sh | $(EWOK_OUT)
	EWOKOS_DIR="$(EWOKOS_DIR)" EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" EWOK_CC="$(EWOK_CC)" EWOK_LD="$(EWOK_LD)" ./scripts/build-raspix-wland.sh

$(EWOK_OUT)/btd: scripts/build-raspix-btd.sh boards/raspi-zero2w/btd_sbc.h boards/raspi-zero2w/btd_sbc.c boards/raspi-zero2w/btd_a2dp.h boards/raspi-zero2w/btd_a2dp.c boards/raspi-zero2w/bt_firmware/SYN43430A1.hcd boards/raspi-zero2w/bt_firmware/SYN43430B0.hcd | $(EWOK_OUT)
	EWOKOS_DIR="$(EWOKOS_DIR)" EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" EWOK_CC="$(EWOK_CC)" EWOK_LD="$(EWOK_LD)" ./scripts/build-raspix-btd.sh

$(EWOK_OUT)/deskhold: $(call ewok_objs,sbin/deskhold) $(EWOK_OUT)/libplatform.a | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_LIBC)

$(EWOK_OUT)/taskmgr: $(call ewok_objs,bin/taskmgr) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/xdeskd: $(call ewok_objs,drivers/xdeskd) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/desk-audio: $(EWOK_OBJ)/bin/media/desk_audio.o $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) -lminimp3 $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/desk-video: $(EWOK_OBJ)/bin/media/desk_video.o $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) -lminimp3 $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/desk-3d: $(EWOK_OBJ)/bin/media/desk_3d.o $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

EWOK_SOKOL_GLES_LIBS := $(if $(and $(filter 1,$(PROJS_MODE)),$(filter yes,$(PGL_G3D)),$(wildcard $(EWOKOS_SDK)/lib/libEGL.a),$(wildcard $(EWOKOS_SDK)/lib/libGLESv2.a)),$(EWOKOS_SDK)/lib/libEGL.a $(EWOKOS_SDK)/lib/libGLESv2.a,)
EWOK_SOKOL_GLES_EXTRA := $(if $(EWOK_SOKOL_GLES_LIBS),-lwidget++ -lx++ -lx -ltinyjson -lclipboard -lewokstl -lfont -lfreetype -liconbuf -lcxx,)

$(EWOK_OUT)/desk-sokol3d: $(EWOK_OBJ)/bin/media/desk_sokol3d.o $(EWOK_SOKOL_LIB) $(EWOK_SOKOL_GLES_LIBS) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC) $(EWOK_SOKOL_GLES_EXTRA)

$(EWOK_OUT)/ewok: $(call ewok_objs,bin/ewok) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) -lsocket -lz $(EWOK_LIBC)

$(EWOK_OUT)/deskvncd: $(call ewok_objs,sbin/deskvncd) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) -lsocket -lz $(EWOK_LIBC)

$(EWOK_OUT)/cpuboost: $(call ewok_objs,sbin/cpuboost) | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(BOARD_BSP_LIBS) $(EWOK_LIBC)

TCC_SRCS = $(wildcard bin/tcc/*.c)
TCC_OBJS = $(patsubst %.c,$(EWOK_OBJ)/%.o,$(TCC_SRCS))
$(TCC_OBJS): $(EWOK_OBJ)/bin/tcc/%.o: bin/tcc/%.c $(wildcard bin/tcc/*.h bin/tcc/*.inc) $(wildcard $(BOARD_MK))
	@mkdir -p $(dir $@)
	$(EWOK_CC) $(EWOK_CFLAGS) -Wno-sign-compare -Wno-implicit-fallthrough -Wno-missing-field-initializers -Wno-unused-variable -DEWOK_TCC_BSP_LIBS='$(BOARD_TCC_BSP_LIBS)' -Ibin/tcc -c $< -o $@

$(EWOK_OUT)/tcc: $(TCC_OBJS) | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) --start-group -lewoksys -lc -lgloss -lopenlibm $(EWOK_LIBGCC) --end-group

TCC_LIB_OBJS = $(EWOK_OBJ)/bin/tcc/lib/libtcc1.o $(EWOK_OBJ)/bin/tcc/lib/lib-arm64.o
$(TCC_LIB_OBJS): $(EWOK_OBJ)/bin/tcc/lib/%.o: bin/tcc/lib/%.c
	@mkdir -p $(dir $@)
	$(EWOK_CC) $(EWOK_CFLAGS) -Wno-sign-compare -Ibin/tcc/include -c $< -o $@

$(EWOK_OUT)/libtcc1.a: $(TCC_LIB_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^

NSH_FEATURES ?= profile-slim
NSH_SRCS := $(shell find nsh/runtime nsh/platform/src libs/ewok-rust-abi -type f \( -name '*.rs' -o -name '*.c' -o -name '*.h' -o -name '*.ld' -o -name '*.syms' -o -name '*.sh' -o -name 'Cargo.toml' \) 2>/dev/null) \
            nsh/platform/build.rs nsh/platform/Cargo.toml usr/system/fonts/SarasaMonoSC-Regular.ttf \
            Cargo.toml Cargo.lock scripts/build-nsh-native.sh bin/media/sokol_three_shm.h

NSH_PRECOMPILE_BIN := target/release/nsh-precompile
NSH_PRECOMPILE_SRCS := nsh/precompile/Cargo.toml nsh/precompile/src/main.rs Cargo.toml Cargo.lock

$(NSH_PRECOMPILE_BIN): $(NSH_PATCHES_STAMP) $(NSH_PRECOMPILE_SRCS)
	cargo build --release -p nsh-precompile

# Track requested NSH_FEATURES + board SDK/BSP so switching features or board
# automatically triggers a rebuild of `/bin/nsh` without needing `FORCE_NSH=1`.
$(EWOK_OUT)/.nsh-features.req: FORCE | $(EWOK_OUT)
	@printf '%s|%s|%s' "$(NSH_FEATURES)" "$(EWOKOS_SDK)" "$(BOARD_BSP_LIBS)" | cmp -s - $@ 2>/dev/null || printf '%s|%s|%s' "$(NSH_FEATURES)" "$(EWOKOS_SDK)" "$(BOARD_BSP_LIBS)" > $@

.PHONY: FORCE
FORCE:

$(EWOK_OUT)/nsh: $(NSH_PATCHES_STAMP) $(NSH_SRCS) $(EWOK_OUT)/.nsh-features.req $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a $(EWOK_OUT)/libplatform.a
	NSH_FEATURES="$(NSH_FEATURES)" EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" BOARD_BSP_LIBS="$(BOARD_BSP_LIBS)" EWOK_TC="$(EWOK_TC)" ./scripts/build-nsh-native.sh

nsh-native: $(NSH_PATCHES_STAMP) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a $(EWOK_OUT)/libplatform.a
	FORCE_NSH=1 NSH_FEATURES="$(NSH_FEATURES)" EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" BOARD_BSP_LIBS="$(BOARD_BSP_LIBS)" EWOK_TC="$(EWOK_TC)" ./scripts/build-nsh-native.sh

# Standalone zero-NSH native Rust SDK & example applications (appType: "rust")
rust-sdk-test: $(HOST_OUT)/deskd_host
	cargo test -p ewok-rt -p ewok-desk -p rust-service-demo -p rust-paint-demo
	cargo check -p ewok-nsh-ui -p rust-nsh-ui-demo

rust-apps-linux: $(LINUX_OUT)/libsokol.a
	./scripts/build-rust-app.sh --target linux --mode service --package rust-service-demo --out $(LINUX_OUT)/rust-service-demo
	./scripts/build-rust-app.sh --target linux --mode gui --package rust-paint-demo --out $(LINUX_OUT)/rust-paint-demo
	./scripts/build-rust-app.sh --target linux --mode nsh-ui --package rust-nsh-ui-demo --out $(LINUX_OUT)/rust-nsh-ui-demo
	./scripts/build-rust-app.sh --target linux --mode sokol --package rust-sokol-ocean --out $(LINUX_OUT)/rust-sokol-ocean

rust-apps-ewokos: $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libplatform.a $(EWOK_OUT)/libdui.a $(EWOK_SOKOL_LIB)
	EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" BOARD_BSP_LIBS="$(BOARD_BSP_LIBS)" EWOK_TC="$(EWOK_TC)" \
		./scripts/build-rust-app.sh --target ewokos --mode service --package rust-service-demo --out $(EWOK_OUT)/rust-service-demo
	EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" BOARD_BSP_LIBS="$(BOARD_BSP_LIBS)" EWOK_TC="$(EWOK_TC)" \
		./scripts/build-rust-app.sh --target ewokos --mode gui --package rust-paint-demo --out $(EWOK_OUT)/rust-paint-demo
	EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" BOARD_BSP_LIBS="$(BOARD_BSP_LIBS)" EWOK_TC="$(EWOK_TC)" \
		./scripts/build-rust-app.sh --target ewokos --mode nsh-ui --package rust-nsh-ui-demo --out $(EWOK_OUT)/rust-nsh-ui-demo
	EWOKOS_SDK="$(EWOKOS_SDK)" EWOK_OUT="$(abspath $(EWOK_OUT))" BOARD_BSP_LIBS="$(BOARD_BSP_LIBS)" EWOK_TC="$(EWOK_TC)" \
		./scripts/build-rust-app.sh --target ewokos --mode sokol --package rust-sokol-ocean --out $(EWOK_OUT)/rust-sokol-ocean

ACTIVE_BOARD_EXTRA_BINS = $(if $(filter 1,$(DESK_INSTALL_BOARD_DRIVERS)),$(BOARD_EXTRA_BINS),)
EWOK_BINS = $(ACTIVE_BOARD_EXTRA_BINS) deskd xdeskd nsh deskhold deskvncd taskmgr desk-audio desk-video desk-3d desk-sokol3d ewok tcc
ewokos: $(EWOK_OUT)/libplatform.a $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a $(EWOK_SOKOL_LIB) $(addprefix $(EWOK_OUT)/,$(EWOK_BINS)) $(EWOK_OUT)/libtcc1.a

# ---------------------------------------------------------------------------
# Deployment staging & disk image (all outputs under $(DEPLOY_OUT))
# ---------------------------------------------------------------------------
# Auto-discover every package directory under apps/ that contains package.json (excluding shared and local WIP agent).
NSH_APPS ?= $(filter-out shared agent,$(patsubst apps/%/package.json,%,$(wildcard apps/*/package.json)))

BASE_RF_DEP := $(if $(and $(BASE_RF_DIR),$(wildcard $(BASE_RF_DIR)/sbin/init)),$(BASE_RF_DIR)/sbin/init,$(HOST_RF_IMG))

$(BASE_ROOTFS)/.stamp: $(BASE_RF_DEP)
	rm -rf $(BASE_ROOTFS)
	mkdir -p $(BASE_ROOTFS)
	@if [ -n "$(BASE_RF_DIR)" ] && [ -d "$(BASE_RF_DIR)" ] && [ -e "$(BASE_RF_DIR)/sbin/init" ]; then \
		echo "[$(BOARD)] staging base rootfs from $(BASE_RF_DIR)"; \
		(cp -cR "$(BASE_RF_DIR)/." "$(BASE_ROOTFS)/" 2>/dev/null || cp -R "$(BASE_RF_DIR)/." "$(BASE_ROOTFS)/"); \
	elif [ -n "$(HOST_RF_IMG)" ] && [ -f "$(HOST_RF_IMG)" ]; then \
		echo "[$(BOARD)] extracting base rootfs from $(HOST_RF_IMG)"; \
		$(E2FSPROGS)/debugfs -R "rdump / $(BASE_ROOTFS)" "$(HOST_RF_IMG)" >/dev/null 2>&1; \
	else \
		echo "ERROR: base rootfs not found for BOARD=$(BOARD). Run 'make BOARD=$(BOARD) ewokos-base' first." >&2; \
		exit 1; \
	fi
	@# /sbin/init must never fall back to the legacy X / startx stack:
	@# init0.rd parks on /sbin/deskhold, so drop /etc/init.rd and init1..7.rd.
	@for n in "" 1 2 3 4 5 6 7; do \
		f=$(BASE_ROOTFS)/etc/init$$n.rd; \
		if [ -e "$$f" ]; then rm -f "$$f"; echo "removed legacy init script: $$f"; fi; \
	done
	@touch $@

EWOK_CLI_ALIASES = app widget service skill window desktop pkg system
EWOK_DRIVER_BINS = deskd xdeskd
EWOK_SBIN_BINS   = deskhold deskvncd
EWOK_BIN_BINS    = nsh taskmgr desk-audio desk-video desk-3d desk-sokol3d ewok tcc

# Guard against silently shadowing or colliding with any upstream EwokOS
# command or app under /bin, /sbin, /drivers, or /apps (except explicit
# board-local drivers under /drivers/$(BOARD_EWOKOS_HW)/).
check-collisions: $(BASE_ROOTFS)/.stamp
	@conflicts=0; \
	for b in $(EWOK_BIN_BINS) $(EWOK_CLI_ALIASES) cc; do \
		if [ -e "$(BASE_ROOTFS)/bin/$$b" ]; then \
			echo "ERROR: /bin/$$b collides with upstream EwokOS base rootfs!" >&2; \
			conflicts=$$((conflicts + 1)); \
		fi; \
	done; \
	for s in $(EWOK_SBIN_BINS) cpuboost; do \
		if [ -e "$(BASE_ROOTFS)/sbin/$$s" ]; then \
			echo "ERROR: /sbin/$$s collides with upstream EwokOS base rootfs!" >&2; \
			conflicts=$$((conflicts + 1)); \
		fi; \
	done; \
	for d in $(EWOK_DRIVER_BINS); do \
		if [ -e "$(BASE_ROOTFS)/drivers/$$d" ]; then \
			echo "ERROR: /drivers/$$d collides with upstream EwokOS base rootfs!" >&2; \
			conflicts=$$((conflicts + 1)); \
		fi; \
	done; \
	for a in $(NSH_APPS) shared; do \
		if [ -e "$(BASE_ROOTFS)/apps/$$a" ]; then \
			echo "ERROR: /apps/$$a collides with upstream EwokOS base rootfs!" >&2; \
			conflicts=$$((conflicts + 1)); \
		fi; \
	done; \
	if [ "$$conflicts" -ne 0 ]; then \
		echo "check-collisions: $$conflicts collision(s) detected against $(BASE_ROOTFS)" >&2; \
		exit 1; \
	fi; \
	echo "check-collisions: OK (0 collisions against $(BASE_ROOTFS))"

# Stage shared C static libraries and public headers into EwokOS SDK_DIR
# (matches ewokos/projects/{ewuikit,kllm,opengl} library staging convention).
install-sdk: $(EWOK_OUT)/libplatform.a $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a $(EWOK_SOKOL_LIB)
	mkdir -p "$(EWOKOS_SDK)/lib" "$(EWOKOS_SDK)/include/desk_os" "$(EWOKOS_SDK)/include/desk" "$(EWOKOS_SDK)/include/dui"
	cp $(EWOK_OUT)/libplatform.a $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a "$(EWOKOS_SDK)/lib/"
	cp -R $(PLATFORM_DIR)/include/desk_os/. "$(EWOKOS_SDK)/include/desk_os/"
	cp -R $(PROTO_DIR)/include/desk/. "$(EWOKOS_SDK)/include/desk/"
	cp -R $(LIBDESK_DIR)/include/desk/. "$(EWOKOS_SDK)/include/desk/"
	cp -R $(LIBDUI_DIR)/include/. "$(EWOKOS_SDK)/include/"
ifdef LIBSOKOL_OBJS
	mkdir -p "$(EWOKOS_SDK)/include/sokol"
	cp $(EWOK_SOKOL_LIB) "$(EWOKOS_SDK)/lib/"
	cp -R $(LIBSOKOL_DIR)/include/sokol/. "$(EWOKOS_SDK)/include/sokol/"
endif
	@echo "[$(PROJECT_NAME)] staged desktop libraries and headers into $(EWOKOS_SDK)"

deploy-rootfs: ewokos $(NSH_PRECOMPILE_BIN)
	rm -rf $(OVERLAY)
	mkdir -p $(OVERLAY)/drivers $(OVERLAY)/sbin $(OVERLAY)/bin \
		$(OVERLAY)/etc/desk/themes $(OVERLAY)/etc/desk/user-themes \
		$(OVERLAY)/usr/system/fonts $(OVERLAY)/usr/system/wallpapers \
		$(OVERLAY)/usr/include $(OVERLAY)/usr/lib/tcc/include \
		$(OVERLAY)/apps
	cp -R usr/system/. $(OVERLAY)/usr/system/
	@if [ "$(DESK_INSTALL_BOARD_DRIVERS)" = "1" ]; then \
		mkdir -p $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW); \
		if echo " $(ACTIVE_BOARD_EXTRA_BINS) " | grep -q ' fbdisplayd '; then \
			cp $(EWOK_OUT)/fbdisplayd $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/fbdisplayd && \
			chmod 755 $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/fbdisplayd; \
		fi; \
		if echo " $(ACTIVE_BOARD_EXTRA_BINS) " | grep -q ' hdmi_soundd '; then \
			cp $(EWOK_OUT)/hdmi_soundd $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/hdmi_soundd && \
			chmod 755 $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/hdmi_soundd; \
		fi; \
		if echo " $(ACTIVE_BOARD_EXTRA_BINS) " | grep -q ' wland '; then \
			cp $(EWOK_OUT)/wland $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/wland && \
			chmod 755 $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/wland; \
		fi; \
		if echo " $(ACTIVE_BOARD_EXTRA_BINS) " | grep -q ' btd '; then \
			cp $(EWOK_OUT)/btd $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/btd && \
			chmod 755 $(OVERLAY)/drivers/$(BOARD_EWOKOS_HW)/btd; \
		fi; \
		if echo " $(ACTIVE_BOARD_EXTRA_BINS) " | grep -q ' cpuboost '; then \
			cp $(EWOK_OUT)/cpuboost $(OVERLAY)/sbin/cpuboost && \
			chmod 755 $(OVERLAY)/sbin/cpuboost; \
		fi; \
	fi
	cp $(addprefix $(EWOK_OUT)/,$(EWOK_DRIVER_BINS)) $(OVERLAY)/drivers/
	cp $(addprefix $(EWOK_OUT)/,$(EWOK_SBIN_BINS)) $(OVERLAY)/sbin/
	cp $(addprefix $(EWOK_OUT)/,$(EWOK_BIN_BINS)) $(OVERLAY)/bin/
	cp -R $(EWOKOS_SDK)/include/. $(OVERLAY)/usr/include/
	cp -R $(PROTO_DIR)/include/. $(OVERLAY)/usr/include/
	cp -R $(PLATFORM_DIR)/include/. $(OVERLAY)/usr/include/
	cp -R $(LIBDESK_DIR)/include/. $(OVERLAY)/usr/include/
	cp -R $(LIBDUI_DIR)/include/. $(OVERLAY)/usr/include/
	cp $(EWOKOS_SDK)/lib/*.a $(OVERLAY)/usr/lib/
	cp $(EWOK_OUT)/libplatform.a $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a $(OVERLAY)/usr/lib/
ifdef LIBSOKOL_OBJS
	cp -R $(LIBSOKOL_DIR)/include/. $(OVERLAY)/usr/include/
	cp $(EWOK_SOKOL_LIB) $(OVERLAY)/usr/lib/
endif
	cp $(EWOK_OUT)/libtcc1.a $(OVERLAY)/usr/lib/tcc/
	cp bin/tcc/include/*.h $(OVERLAY)/usr/lib/tcc/include/
	./scripts/stage-media.sh "$(OVERLAY)/usr/media"
	@for app in rust-service-demo rust-paint-demo rust-nsh-ui-demo rust-sokol-ocean; do \
		if [ -x "$(EWOK_OUT)/$$app" ]; then \
			mkdir -p "$(OVERLAY)/apps/$$app"; \
			cp "$(EWOK_OUT)/$$app" "$(OVERLAY)/apps/$$app/$$app"; \
			chmod 755 "$(OVERLAY)/apps/$$app/$$app"; \
			if [ -f "examples/rust/$$app/package.json" ]; then \
				cp "examples/rust/$$app/package.json" "$(OVERLAY)/apps/$$app/package.json"; \
			fi; \
			if [ -d "examples/rust/$$app/res" ]; then \
				cp -R "examples/rust/$$app/res" "$(OVERLAY)/apps/$$app/"; \
			fi; \
		fi; \
	done
	@if [ -d "apps/shared" ]; then \
		mkdir -p "$(OVERLAY)/apps/shared"; \
		for f in apps/shared/*.tsx apps/shared/*.ts apps/shared/*.jsx apps/shared/*.js apps/shared/package.json; do \
			case "$$f" in *.test.*|*'*'*) continue ;; esac; \
			if [ -f "$$f" ]; then cp "$$f" "$(OVERLAY)/apps/shared/"; fi; \
		done; \
	fi
	@for app in $(NSH_APPS); do \
		mkdir -p "$(OVERLAY)/apps/$$app"; \
		find "apps/$$app" -type f \( -name '*.tsx' -o -name '*.ts' -o -name '*.jsx' -o -name '*.js' -o -name '*.json' -o -name '*.md' \) ! -name '*.test.*' ! -name '*.d.ts' ! -path '*/node_modules/*' | while IFS= read -r f; do \
			rel="$${f#apps/$$app/}"; \
			mkdir -p "$(OVERLAY)/apps/$$app/$$(dirname "$$rel")"; \
			cp "$$f" "$(OVERLAY)/apps/$$app/$$rel"; \
		done; \
		if [ -d "apps/$$app/assets" ]; then cp -R "apps/$$app/assets" "$(OVERLAY)/apps/$$app/"; fi; \
	done
	./$(NSH_PRECOMPILE_BIN) "$(OVERLAY)/apps"
	cp -R etc/desk/. $(OVERLAY)/etc/desk/
	cp etc/desk.json $(OVERLAY)/etc/desk.json
	@if [ "$(DESK_INSTALL_BOARD_CFG)" = "1" ]; then \
		cp $(BOARD_INIT_RD) $(OVERLAY)/etc/desk/init0.rd; \
		cp $(BOARD_DISPLAY_JSON) $(OVERLAY)/etc/desk/display.json; \
	fi
	@if [ "$(DESK_INSTALL_BOARD_CFG)" = "1" ] && [ "$(DESK_TAKEOVER_INIT)" = "1" ]; then \
		cp $(BOARD_INIT_RD) $(OVERLAY)/etc/init0.rd; \
		cp $(BOARD_DISPLAY_JSON) $(OVERLAY)/etc/display.json; \
	fi
	@if [ "$(DESK_INSTALL_BOARD_DRIVERS)" = "1" ] && [ -n "$(BOARD_OVERLAY_DIR)" ] && [ -d "$(BOARD_OVERLAY_DIR)" ]; then \
		cp -R "$(BOARD_OVERLAY_DIR)/." "$(OVERLAY)/"; \
	fi
	@if [ -d "$(BOARD_LOCAL_OVERLAY)" ]; then \
		cp -R "$(BOARD_LOCAL_OVERLAY)/." "$(OVERLAY)/"; \
	fi
	@if [ -n "$${WIFI_SSID:-}" ]; then \
		mkdir -p "$(OVERLAY)/etc/wlan"; \
		python3 -c 'import json,os,sys; p=sys.argv[1]; d={"network":[{"ssid":os.environ["WIFI_SSID"],"passwd":os.environ.get("WIFI_PASSWD",""),"priority":20}]}; open(p,"w").write(json.dumps(d,indent=2)+"\n")' "$(OVERLAY)/etc/wlan/network.json"; \
		echo "[$(BOARD)] wrote /etc/wlan/network.json for SSID=$$WIFI_SSID"; \
	fi
	@if [ -f "$(OVERLAY)/etc/wlan/network.json" ]; then chmod 666 "$(OVERLAY)/etc/wlan/network.json"; fi
	chmod 777 $(OVERLAY)/etc/desk $(OVERLAY)/etc/desk/user-themes $(OVERLAY)/apps
	chmod 666 $(OVERLAY)/etc/desk/theme.json $(OVERLAY)/etc/desk/fonts.json $(OVERLAY)/etc/desk/session.json $(OVERLAY)/etc/desk/pkg.json $(OVERLAY)/etc/desk/ewok-agent.json
	chmod 755 $(OVERLAY)/etc/desk/themes $(addprefix $(OVERLAY)/drivers/,$(EWOK_DRIVER_BINS)) $(addprefix $(OVERLAY)/sbin/,$(EWOK_SBIN_BINS)) $(addprefix $(OVERLAY)/bin/,$(EWOK_BIN_BINS))
	@echo "[$(PROJECT_NAME)] staged $(OVERLAY) (BOARD=$(BOARD), PROJS_MODE=$(PROJS_MODE), TAKEOVER=$(DESK_TAKEOVER_INIT))"

# Subproject integration target (matches ewokos/projects/* & ewokos/system/* TARGET_DIR convention).
# Usage: make install-rootfs TARGET_DIR=/path/to/ewokos/system/build_aarch64/virt/rootfs
install-rootfs: deploy-rootfs
	@if [ -z "$(TARGET_DIR)" ]; then \
		echo "Usage: make install-rootfs TARGET_DIR=/path/to/rootfs" >&2; exit 1; \
	fi
	mkdir -p "$(TARGET_DIR)"
	cp -R "$(OVERLAY)/." "$(TARGET_DIR)/"
	@for alias in $(EWOK_CLI_ALIASES); do \
		ln -f "$(TARGET_DIR)/bin/ewok" "$(TARGET_DIR)/bin/$$alias"; \
	done
	ln -f "$(TARGET_DIR)/bin/tcc" "$(TARGET_DIR)/bin/cc"
	@echo "[$(PROJECT_NAME)] installed overlay into $(TARGET_DIR) (DESK_TAKEOVER_INIT=$(DESK_TAKEOVER_INIT))"

# ---------------------------------------------------------------------------
# Multi-OS Linux / Unkernel build & rootfs overlay targets (BOARD_OS=linux)
# ---------------------------------------------------------------------------
LINUX_CC      = $(ZIG) cc -target $(LINUX_ZIG_TARGET)
LINUX_AR      = $(ZIG) ar
LINUX_CFLAGS  = -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
                -I$(PROTO_DIR)/include -I$(PROTO_DIR)/include/desk \
                -I$(PLATFORM_DIR)/include -I$(LIBDESK_DIR)/include -I$(LIBDUI_DIR)/include
LINUX_LDFLAGS = -static -Wl,--strip-debug
LINUX_TARBALL = $(DEPLOY_OUT)/ewokos-desktop-$(BOARD)-$(BOARD_ARCH).tar.gz

# Headers shared by every Linux library/program (deskd and its clients must never
# be built against different protocol layouts).
LINUX_HDRS = $(wildcard $(PROTO_DIR)/include/desk/*.h $(PLATFORM_DIR)/include/desk_os/*.h \
             $(LIBDESK_DIR)/include/desk/*.h $(LIBDESK_DIR)/src/*.h \
             $(LIBDUI_DIR)/include/dui/*.h $(LIBDUI_DIR)/src/*.h \
             drivers/deskd/*.h drivers/deskd/backends/*.h bin/ewok/*.h bin/media/*.h)
$(addprefix $(LINUX_OUT)/,libprotocol.a libplatform.a libdesk.a libdui.a \
    deskd deskhold ewok nsh desk-3d desk-audio desk-video taskmgr): $(LINUX_HDRS)

# The linux-* targets need a board with BOARD_OS=linux; any other board would
# stage into (and install over) an unrelated tree.
linux-board-check:
	@if [ "$(BOARD_OS)" != "linux" ]; then \
		echo "error: BOARD=$(BOARD) is not a Linux board; use e.g. make BOARD=linux-unkernel" >&2; exit 1; \
	fi
.PHONY: linux-board-check linux linux-nsh linux-rootfs linux-tarball linux-unkernel-image

$(LINUX_OUT):
	mkdir -p $@

$(LINUX_OUT)/libprotocol.a: $(wildcard $(PROTO_DIR)/src/*.c) | $(LINUX_OUT)
	@rm -f $@ $(LINUX_OUT)/proto_*.o
	@for f in $(filter %.c,$^); do \
		$(LINUX_CC) $(LINUX_CFLAGS) -c "$$f" -o "$(LINUX_OUT)/proto_$$(basename $$f .c).o" || exit 1; \
	done
	$(LINUX_AR) rcs $@ $(LINUX_OUT)/proto_*.o

$(LINUX_OUT)/libplatform.a: $(wildcard $(PLATFORM_DIR)/src/posix/*.c) | $(LINUX_OUT)
	@rm -f $@ $(LINUX_OUT)/plat_*.o
	@for f in $(filter %.c,$^); do \
		$(LINUX_CC) $(LINUX_CFLAGS) -c "$$f" -o "$(LINUX_OUT)/plat_$$(basename $$f .c).o" || exit 1; \
	done
	$(LINUX_AR) rcs $@ $(LINUX_OUT)/plat_*.o

$(LINUX_OUT)/libdesk.a: $(LIBDESK_DIR)/src/client.c $(LIBDESK_DIR)/src/posix/transport_posix.c | $(LINUX_OUT)
	@rm -f $@ $(LINUX_OUT)/desk_*.o
	@for f in $(filter %.c,$^); do \
		$(LINUX_CC) $(LINUX_CFLAGS) -c "$$f" -o "$(LINUX_OUT)/desk_$$(basename $$f .c).o" || exit 1; \
	done
	$(LINUX_AR) rcs $@ $(LINUX_OUT)/desk_*.o

$(LINUX_OUT)/libdui.a: $(wildcard $(LIBDUI_DIR)/src/*.c) $(wildcard $(LIBDUI_DIR)/src/posix/*.c) | $(LINUX_OUT)
	@rm -f $@ $(LINUX_OUT)/dui_*.o
	@for f in $(filter %.c,$^); do \
		$(LINUX_CC) $(LINUX_CFLAGS) -c "$$f" -o "$(LINUX_OUT)/dui_$$(basename $$f .c).o" || exit 1; \
	done
	$(LINUX_AR) rcs $@ $(LINUX_OUT)/dui_*.o

$(LINUX_OUT)/deskd: $(wildcard drivers/deskd/*.c) $(wildcard drivers/deskd/backends/linux/*.c) \
                    $(LINUX_OUT)/libdui.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) -Idrivers/deskd $(LINUX_LDFLAGS) \
		$(wildcard drivers/deskd/*.c) $(wildcard drivers/deskd/backends/linux/*.c) \
		$(LINUX_OUT)/libdui.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -lm -o $@

$(LINUX_OUT)/deskhold: sbin/deskhold/deskhold.c $(LINUX_OUT)/libplatform.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(LINUX_LDFLAGS) sbin/deskhold/deskhold.c $(LINUX_OUT)/libplatform.a -lpthread -o $@

$(LINUX_OUT)/ewok: $(wildcard bin/ewok/*.c) $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) -Ibin/ewok -DEWOK_HAVE_LIBDESK=1 -DEWOK_NO_ZLIB=1 $(LINUX_LDFLAGS) \
		$(wildcard bin/ewok/*.c) $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -o $@

LINUX_LIBJPEG_DIR  = $(EWOKOS_DIR)/system/gui/libs/libjpeg
LINUX_MINIMP3_INC  = -I$(EWOKOS_DIR)/system/gui/libs/minimp3/include
LINUX_JPEG_SRCS    = jcapimin.c jcapistd.c jdapimin.c jdapistd.c \
                     jctrans.c jcparam.c jdatadst.c jcinit.c jcmaster.c \
                     jcmarker.c jcomapi.c jutils.c jerror.c jmemmgr.c \
                     jcprepct.c jccoefct.c jccolor.c jcsample.c jchuff.c \
                     jdmaster.c jdinput.c jdcoefct.c jdpostct.c jdmainct.c jdmerge.c jdmarker.c \
                     jdatasrc.c jdcolor.c jdsample.c jdtrans.c \
                     jdphuff.c jdhuff.c jddctmgr.c jquant1.c jquant2.c \
                     jmemnobs.c jdarith.c jidctint.c jidctred.c jidctfst.c jidctflt.c \
                     jfdctint.c jcdctmgr.c jcphuff.c jfdctfst.c jfdctflt.c jsimd_none.c

$(LINUX_OUT)/libjpeg.a: $(addprefix $(LINUX_LIBJPEG_DIR)/,$(LINUX_JPEG_SRCS)) | $(LINUX_OUT)
	@mkdir -p $(LINUX_OUT)/jpeg_obj $(LINUX_OUT)/jpeg_inc
	@printf '#include <stdint.h>\ntypedef uintptr_t ewokos_addr_t;\n' > $(LINUX_OUT)/jpeg_inc/ewokos_config.h
	@rm -f $@ $(LINUX_OUT)/jpeg_obj/*.o
	@for f in $^; do \
		$(LINUX_CC) -std=gnu11 -O2 -DHAVE_CONFIG_H -I$(LINUX_LIBJPEG_DIR) -I$(LINUX_OUT)/jpeg_inc \
			-Wno-unused-parameter -Wno-sign-compare -Wno-shift-negative-value \
			-c "$$f" -o "$(LINUX_OUT)/jpeg_obj/$$(basename $$f .c).o" || exit 1; \
	done
	$(LINUX_AR) rcs $@ $(LINUX_OUT)/jpeg_obj/*.o

$(LINUX_OUT)/desk-3d: bin/media/desk_3d.c bin/media/ewok_pcm.h $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) -Ibin/media $(LINUX_LDFLAGS) \
		bin/media/desk_3d.c $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -lm -o $@

$(LINUX_OUT)/libsokol.a: $(LIBSOKOL_SRCS) $(LIBSOKOL_HDRS) $(SOKOL_VENDOR_DIR)/sokol_gfx.h $(SOKOL_VENDOR_DIR)/util/sokol_shape.h | $(LINUX_OUT)
	@rm -f $@ $(LINUX_OUT)/sokol_*.o
	@for f in $(LIBSOKOL_SRCS); do \
		$(LINUX_CC) $(LINUX_CFLAGS) $(SOKOL_BACKEND_FLAGS) $(SOKOL_INC) -c "$$f" -o "$(LINUX_OUT)/sokol_$$(basename $$f .c).o" || exit 1; \
	done
	$(LINUX_AR) rcs $@ $(LINUX_OUT)/sokol_*.o

$(LINUX_OUT)/desk-sokol3d: bin/media/desk_sokol3d.c bin/media/ewok_pcm.h bin/media/sokol_three_shm.h $(LINUX_OUT)/libsokol.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(SOKOL_BACKEND_FLAGS) $(SOKOL_INC) -Ibin/media $(LINUX_LDFLAGS) \
		bin/media/desk_sokol3d.c $(LINUX_OUT)/libsokol.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -lm -o $@

# Explicit integration benchmark only; not part of the deployed image.
$(LINUX_OUT)/sokol-window-bench: tests/sokol_window_bench.c bin/media/sokol_three_shm.h $(LINUX_OUT)/libsokol.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(SOKOL_INC) -Ibin/media $(LINUX_LDFLAGS) \
		$(filter %.c %.a,$^) -lpthread -lm -o $@

# A dynamic musl loader is required for dlopen of Vulkan/EGL. Keep this
# binary separate so switching profiles cannot reuse a static archive.
GPU_LINUX_TARGET ?= aarch64-unknown-linux-musl
GPU_LINUX_LIB = $(BUILD)/sdesk-gpu/$(GPU_LINUX_TARGET)/release/libsdesk_gpu.a
$(GPU_LINUX_LIB): $(GPU_DEPS)
	$(GPU_BUILD) --target-dir $(BUILD)/sdesk-gpu --target $(GPU_LINUX_TARGET)

$(LINUX_OUT)/desk-sokol3d-gpu: bin/media/desk_sokol3d.c bin/media/ewok_pcm.h bin/media/sokol_three_shm.h $(GPU_C_SRCS) $(LIBSOKOL_HDRS) $(GPU_LINUX_LIB) \
        $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(GPU_CFLAGS) -Ibin/media -dynamic -Wl,--strip-debug \
		$(filter %.c %.a,$^) -ldl -lunwind -lpthread -lm -o $@

LINUX_SOKOL_BIN = $(LINUX_OUT)/desk-sokol3d$(if $(filter 1,$(SOKOL_GPU)),-gpu)

$(LINUX_OUT)/sokol3d-demo: $(LIBSOKOL_DIR)/apps/sokol3d-demo/sokol3d_demo.c $(LINUX_OUT)/libsokol.a $(LIBSOKOL_HDRS) | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(SOKOL_BACKEND_FLAGS) -DSOKOL3D_DEMO_STANDALONE $(SOKOL_INC) $(LINUX_LDFLAGS) \
		$(LIBSOKOL_DIR)/apps/sokol3d-demo/sokol3d_demo.c $(LINUX_OUT)/libsokol.a \
		-lpthread -lm -o $@

$(LINUX_OUT)/sokol3d-demo-gpu: $(LIBSOKOL_DIR)/apps/sokol3d-demo/sokol3d_demo.c $(GPU_C_SRCS) $(LIBSOKOL_HDRS) $(GPU_LINUX_LIB) | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(GPU_CFLAGS) -DSOKOL3D_DEMO_STANDALONE -dynamic -Wl,--strip-debug \
		$(filter %.c %.a,$^) -ldl -lunwind -lpthread -lm -o $@

LINUX_SOKOL_DEMO_BIN = $(LINUX_OUT)/sokol3d-demo$(if $(filter 1,$(SOKOL_GPU)),-gpu)

$(LINUX_OUT)/desk-audio: bin/media/desk_audio.c bin/media/ewok_pcm.h $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) -Ibin/media $(LINUX_MINIMP3_INC) $(LINUX_LDFLAGS) \
		bin/media/desk_audio.c $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -lm -o $@

$(LINUX_OUT)/desk-video: bin/media/desk_video.c bin/media/ewok_pcm.h $(LINUX_OUT)/libjpeg.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) -Ibin/media -I$(LINUX_LIBJPEG_DIR) $(LINUX_MINIMP3_INC) $(LINUX_LDFLAGS) \
		bin/media/desk_video.c $(LINUX_OUT)/libjpeg.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -lm -o $@

$(LINUX_OUT)/taskmgr: bin/taskmgr/taskmgr.c $(LINUX_OUT)/libdui.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a | $(LINUX_OUT)
	$(LINUX_CC) $(LINUX_CFLAGS) $(LINUX_LDFLAGS) \
		bin/taskmgr/taskmgr.c $(LINUX_OUT)/libdui.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
		-lpthread -lm -o $@

$(LINUX_OUT)/nsh: $(NSH_PATCHES_STAMP) $(NSH_SRCS) $(LINUX_OUT)/libdui.a $(LINUX_OUT)/libdesk.a $(LINUX_OUT)/libplatform.a $(LINUX_OUT)/libprotocol.a \
                  $(wildcard nsh/runtime/os_abi/*.c) $(wildcard nsh/runtime/os_abi/posix/*.c) \
                  scripts/build-nsh-linux.sh | $(LINUX_OUT)
	./scripts/build-nsh-linux.sh

linux-nsh: linux-board-check $(LINUX_OUT)/nsh

linux: linux-board-check $(LINUX_OUT)/deskd $(LINUX_OUT)/deskhold $(LINUX_OUT)/ewok $(LINUX_OUT)/nsh \
       $(LINUX_OUT)/desk-3d $(LINUX_SOKOL_BIN) $(LINUX_SOKOL_DEMO_BIN) $(LINUX_OUT)/desk-audio $(LINUX_OUT)/desk-video $(LINUX_OUT)/taskmgr
	@echo "[$(BOARD)] built $(LINUX_ZIG_TARGET) desktop stack in $(LINUX_OUT) (renderer: $(LINUX_SOKOL_BIN))"

linux-rootfs: linux $(NSH_PRECOMPILE_BIN)
	rm -rf $(OVERLAY)
	mkdir -p $(OVERLAY)/drivers $(OVERLAY)/sbin $(OVERLAY)/bin \
		$(OVERLAY)/etc/desk/themes $(OVERLAY)/etc/desk/user-themes \
		$(OVERLAY)/usr/system/fonts $(OVERLAY)/usr/system/wallpapers \
		$(OVERLAY)/usr/media/audio $(OVERLAY)/usr/media/video \
		$(OVERLAY)/apps $(OVERLAY)/run/desk $(OVERLAY)/tmp
	cp $(LINUX_OUT)/deskd $(OVERLAY)/drivers/deskd
	cp $(LINUX_OUT)/deskhold $(OVERLAY)/sbin/deskhold
	cp $(LINUX_OUT)/ewok $(OVERLAY)/bin/ewok
	cp $(LINUX_OUT)/nsh $(OVERLAY)/bin/nsh
	cp $(LINUX_OUT)/desk-3d $(OVERLAY)/bin/desk-3d
	cp $(LINUX_SOKOL_BIN) $(OVERLAY)/bin/desk-sokol3d
	cp $(LINUX_SOKOL_DEMO_BIN) $(OVERLAY)/bin/sokol3d-demo
	cp $(LINUX_OUT)/desk-audio $(OVERLAY)/bin/desk-audio
	cp $(LINUX_OUT)/desk-video $(OVERLAY)/bin/desk-video
	cp $(LINUX_OUT)/taskmgr $(OVERLAY)/bin/taskmgr
	@for alias in $(EWOK_CLI_ALIASES); do \
		ln -sf ewok "$(OVERLAY)/bin/$$alias"; \
	done
	cp -R usr/system/. $(OVERLAY)/usr/system/
	./scripts/stage-media.sh "$(OVERLAY)/usr/media"
	@for app in rust-service-demo rust-paint-demo rust-nsh-ui-demo rust-sokol-ocean; do \
		src="$(LINUX_OUT)/$$app"; \
		if [ "$$app" = "rust-sokol-ocean" ] && [ "$(SOKOL_GPU)" = "1" ] && [ -x "$(LINUX_OUT)/rust-sokol-ocean-gpu" ]; then \
			src="$(LINUX_OUT)/rust-sokol-ocean-gpu"; \
		fi; \
		if [ -x "$$src" ]; then \
			mkdir -p "$(OVERLAY)/apps/$$app"; \
			cp "$$src" "$(OVERLAY)/apps/$$app/$$app"; \
			chmod 755 "$(OVERLAY)/apps/$$app/$$app"; \
			if [ -f "examples/rust/$$app/package.json" ]; then \
				cp "examples/rust/$$app/package.json" "$(OVERLAY)/apps/$$app/package.json"; \
			fi; \
			if [ -d "examples/rust/$$app/res" ]; then \
				cp -R "examples/rust/$$app/res" "$(OVERLAY)/apps/$$app/"; \
			fi; \
		fi; \
	done
	@if [ -d "apps/shared" ]; then \
		mkdir -p "$(OVERLAY)/apps/shared"; \
		for f in apps/shared/*.tsx apps/shared/*.ts apps/shared/*.jsx apps/shared/*.js apps/shared/package.json; do \
			case "$$f" in *.test.*|*'*'*) continue ;; esac; \
			if [ -f "$$f" ]; then cp "$$f" "$(OVERLAY)/apps/shared/"; fi; \
		done; \
	fi
	@for app in $(NSH_APPS); do \
		mkdir -p "$(OVERLAY)/apps/$$app"; \
		find "apps/$$app" -type f \( -name '*.tsx' -o -name '*.ts' -o -name '*.jsx' -o -name '*.js' -o -name '*.json' -o -name '*.md' \) ! -name '*.test.*' ! -name '*.d.ts' ! -path '*/node_modules/*' | while IFS= read -r f; do \
			rel="$${f#apps/$$app/}"; \
			mkdir -p "$(OVERLAY)/apps/$$app/$$(dirname "$$rel")"; \
			cp "$$f" "$(OVERLAY)/apps/$$app/$$rel"; \
		done; \
		if [ -d "apps/$$app/assets" ]; then cp -R "apps/$$app/assets" "$(OVERLAY)/apps/$$app/"; fi; \
	done
	./$(NSH_PRECOMPILE_BIN) "$(OVERLAY)/apps"
	cp -R etc/desk/. $(OVERLAY)/etc/desk/
	cp etc/desk.json $(OVERLAY)/etc/desk.json
	@if [ -n "$(BOARD_OVERLAY_DIR)" ] && [ -d "$(BOARD_OVERLAY_DIR)" ]; then \
		cp -R "$(BOARD_OVERLAY_DIR)/." "$(OVERLAY)/"; \
	fi
	@if [ -d "$(BOARD_LOCAL_OVERLAY)" ]; then \
		cp -R "$(BOARD_LOCAL_OVERLAY)/." "$(OVERLAY)/"; \
	fi
	chmod 755 $(OVERLAY)/drivers/deskd $(OVERLAY)/sbin/deskhold $(OVERLAY)/bin/ewok $(OVERLAY)/bin/nsh \
		$(OVERLAY)/bin/desk-3d $(OVERLAY)/bin/desk-sokol3d $(OVERLAY)/bin/sokol3d-demo $(OVERLAY)/bin/desk-audio $(OVERLAY)/bin/desk-video $(OVERLAY)/bin/taskmgr
	@if [ -f "$(OVERLAY)/sbin/desk-init" ]; then chmod 755 "$(OVERLAY)/sbin/desk-init"; fi
	chmod 777 $(OVERLAY)/etc/desk $(OVERLAY)/etc/desk/user-themes $(OVERLAY)/apps $(OVERLAY)/tmp
	chmod 666 $(OVERLAY)/etc/desk/theme.json $(OVERLAY)/etc/desk/fonts.json $(OVERLAY)/etc/desk/session.json $(OVERLAY)/etc/desk/pkg.json $(OVERLAY)/etc/desk/ewok-agent.json
	@echo "[$(BOARD)] staged Linux rootfs overlay -> $(OVERLAY)"

linux-tarball: linux-rootfs
	mkdir -p $(DEPLOY_OUT)
	tar -czf $(LINUX_TARBALL) -C $(OVERLAY) .
	@echo "[$(BOARD)] packaged $(LINUX_TARBALL) ($$(du -h $(LINUX_TARBALL) | cut -f1))"

linux-unkernel-image: linux-rootfs
	./scripts/build-unkernel-distro.sh

# Fast-path: when $(DISK_IMG) already exists and no binary/font/wallpaper/board-config/base-image
# changed since the last full build, patch /apps/* and /etc/desk/* in-place (< 0.2s).
# Otherwise clone the cached $(BASE_ROOTFS) (APFS CoW on macOS) and run mke2fs.
deploy-image: ewokos $(BASE_ROOTFS)/.stamp check-collisions
	@need_full=0; \
	if [ "$${FORCE_FULL_IMAGE:-0}" = "1" ] || [ -n "$${WIFI_SSID:-}" ] || [ ! -f "$(DISK_IMG)" ] || [ ! -f "$(BINS_STAMP)" ]; then \
		need_full=1; \
	else \
		for f in $(addprefix $(EWOK_OUT)/,$(EWOK_BINS)) \
		         $(BOARD_MK) $(BOARD_INIT_RD) $(BOARD_DISPLAY_JSON) \
		         usr/system/fonts/SarasaMonoSC-Regular.ttf \
		         usr/system/logo.png \
		         usr/system/logo-mark.png \
		         usr/system/wallpapers/*.jpg \
		         usr/system/wallpapers/*.jpeg \
		         usr/system/wallpapers/*.png \
		         $(BASE_ROOTFS)/.stamp; do \
			if [ -e "$$f" ] && [ "$$f" -nt "$(BINS_STAMP)" ]; then \
				need_full=1; break; \
			fi; \
		done; \
		for d in $(BOARD_OVERLAY_DIR) $(BOARD_LOCAL_OVERLAY); do \
			if [ -n "$$d" ] && [ -d "$$d" ] && [ -n "$$(find "$$d" -type f -newer "$(BINS_STAMP)" 2>/dev/null)" ]; then \
				need_full=1; break; \
			fi; \
		done; \
	fi; \
	if [ "$$need_full" = "0" ]; then \
		E2FSPROGS="$(E2FSPROGS)" NSH_APPS="$(NSH_APPS)" BOARD_INIT_RD="$(BOARD_INIT_RD)" BOARD_DISPLAY_JSON="$(BOARD_DISPLAY_JSON)" ./scripts/sync-image-apps.sh "$(DISK_IMG)"; \
	else \
		$(MAKE) --no-print-directory BOARD="$(BOARD)" deploy-rootfs && \
		rm -rf $(STAGE) && \
		mkdir -p $(DEPLOY_OUT) && \
		(cp -cR $(BASE_ROOTFS) $(STAGE) 2>/dev/null || cp -R $(BASE_ROOTFS) $(STAGE)) && \
		rm -f $(STAGE)/.stamp && \
		cp -R $(OVERLAY)/. $(STAGE)/ && \
		for alias in $(EWOK_CLI_ALIASES); do \
			ln -f $(STAGE)/bin/ewok $(STAGE)/bin/$$alias; \
		done && \
		ln -f $(STAGE)/bin/tcc $(STAGE)/bin/cc && \
		chmod 777 $(STAGE)/etc/desk $(STAGE)/etc/desk/user-themes $(STAGE)/apps && \
		chmod 666 $(STAGE)/etc/desk/theme.json $(STAGE)/etc/desk/fonts.json $(STAGE)/etc/desk/session.json $(STAGE)/etc/desk/pkg.json $(STAGE)/etc/desk/ewok-agent.json && \
		if [ -f "$(STAGE)/etc/wlan/network.json" ]; then chmod 666 "$(STAGE)/etc/wlan/network.json"; fi && \
		chmod 755 $(STAGE)/etc/desk/themes && \
		if [ ! -x $(STAGE)/sbin/deskhold ]; then \
			echo "ERROR: /sbin/deskhold missing in $(STAGE)" >&2; exit 1; fi && \
		if ! grep -q '^@/sbin/deskhold$$' $(STAGE)/etc/init0.rd; then \
			echo "ERROR: /etc/init0.rd does not end with @/sbin/deskhold" >&2; exit 1; fi && \
		rm -f $(DISK_IMG) && \
		$(E2FSPROGS)/mke2fs -q -t ext3 -L rootfs -b 4096 -I 128 -d $(STAGE) -F $(DISK_IMG) $(BOARD_ROOTFS_SIZE) && \
		rm -rf $(STAGE) $(OVERLAY) && \
		if $(E2FSPROGS)/debugfs -R "stat /etc/init.rd" $(DISK_IMG) 2>/dev/null | grep -q 'Inode:'; then \
			echo "ERROR: /etc/init.rd exists in the built image" >&2; exit 1; fi && \
		$(E2FSPROGS)/debugfs -R "cat /etc/init0.rd" $(DISK_IMG) 2>/dev/null \
			| grep -E 'fbdisplayd|usbhostd|wland|deskd|xdeskd|/sbin/deskhold|/bin/nsh|netd' | sed 's/^/image init0.rd: /' && \
		touch $(BINS_STAMP) && \
		echo "built $(DISK_IMG) (BOARD=$(BOARD), full)"; \
	fi

deploy-apps:
	@if [ -f "$(DISK_IMG)" ]; then \
		E2FSPROGS="$(E2FSPROGS)" NSH_APPS="$(NSH_APPS)" BOARD_INIT_RD="$(BOARD_INIT_RD)" BOARD_DISPLAY_JSON="$(BOARD_DISPLAY_JSON)" ./scripts/sync-image-apps.sh "$(DISK_IMG)"; \
	else \
		$(MAKE) --no-print-directory BOARD="$(BOARD)" deploy-image; \
	fi

sdcard-image: deploy-image
	@if [ "$(BOARD_IMAGE_FORMAT)" != "sdcard-mbr" ]; then \
		echo "ERROR: BOARD=$(BOARD) uses BOARD_IMAGE_FORMAT=$(BOARD_IMAGE_FORMAT), not sdcard-mbr." >&2; \
		exit 1; \
	fi
	@if [ ! -f "$(BOARD_KERNEL_IMG)" ]; then \
		echo "ERROR: kernel image not found: $(BOARD_KERNEL_IMG). Run 'make BOARD=$(BOARD) ewokos-base' first." >&2; \
		exit 1; \
	fi
	python3 scripts/build-sdcard-image.py \
		--bootfs-dir "$(BOARD_BOOTFS_DIR)" \
		--kernel "$(BOARD_KERNEL_IMG)" \
		--kernel-name "$(BOARD_KERNEL_DST)" \
		--bootfs-extra $(BOARD_BOOTFS_EXTRA) \
		--bootfs-mb "$(BOARD_BOOTFS_SIZE_MB)" \
		--bootfs-label "$(BOARD_BOOTFS_LABEL)" \
		--rootfs "$(DISK_IMG)" \
		--output "$(SDCARD_IMG)"

flash:
	@if [ -z "$(SD_DISK)" ]; then \
		echo "Usage: sudo make BOARD=$(BOARD) flash SD_DISK=/dev/diskN" >&2; \
		exit 1; \
	fi
	@if [ ! -f "$(SDCARD_IMG)" ]; then \
		echo "ERROR: $(SDCARD_IMG) not found. Run 'make BOARD=$(BOARD) sdcard-image' first." >&2; \
		exit 1; \
	fi
	./scripts/flash-sdcard.sh "$(SDCARD_IMG)" "$(SD_DISK)"

registry:
	python3 scripts/ewok-registry.py

run:
	scripts/run-qemu.sh

verify: test check-fonts check-qemu check-collisions platform-test ewokos
	@echo "all checks passed"
