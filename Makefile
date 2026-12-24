# ewokos-desktop — Pure-EwokOS Native Desktop Stack:
#   libs/protocol  Desk Protocol v1.0 headers & reference C11 implementation
#   libs/libdesk   Desk Protocol client library
#   libs/libdui    Drawing primitives (SDF), fonts, theme tokens, gfx helpers
#   native/        Native C drivers & system binaries:
#                    deskd    - Compositor & minimal WM (/drivers/deskd -> /dev/desk)
#                    audiod   - Multi-stream audio mixer (/drivers/audiod -> /dev/audio)
#                    xdeskd   - XWayland-style /dev/x -> /dev/desk zero-copy bridge
#                    media    - Subsurface engines (/bin/desk-audio, desk-video, desk-3d)
#                    taskmgr  - Native C Task Manager (/bin/taskmgr)
#                    deskhold - Boot hold helper (/bin/deskhold)
#   nsh/platform/  Shared NSH pixel GUI platform crate (nsh-platform-ewokos)
#   nsh/runtime/   Unified pure-EwokOS native multi-app NSH runtime (/bin/nsh)
#   apps/          NSH apps (desktop, finder, music, video, studio3d, settings, hello)
#
# All build and image artifacts land under build/ (and target/ for Cargo);
# deploy/ stays pure version-controlled configuration. See docs/architecture.md.

CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -g
WARN     = -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion \
           -Wstrict-prototypes -Wmissing-prototypes -Werror

PROTO_DIR   = libs/protocol
LIBDESK_DIR = libs/libdesk
LIBDUI_DIR  = libs/libdui

PROTO_INC   = -I$(PROTO_DIR)/include
DUI_INC     = -I$(PROTO_DIR)/include -I$(LIBDUI_DIR)/include

BUILD       = build
HOST_OUT    = $(BUILD)/host
DEPLOY_OUT  = $(BUILD)/deploy
OVERLAY     = $(DEPLOY_OUT)/rootfs_overlay
STAGE       = $(DEPLOY_OUT)/rootfs_stage
BASE_ROOTFS = $(DEPLOY_OUT)/base_rootfs
BINS_STAMP  = $(DEPLOY_OUT)/.bins.stamp
DISK_IMG    = $(DEPLOY_OUT)/root_aarch64-desk.img

OBJS        = $(HOST_OUT)/desk_geometry.o $(HOST_OUT)/desk_protocol.o
TESTS       = $(HOST_OUT)/test_geometry $(HOST_OUT)/test_protocol \
              $(HOST_OUT)/test_theme $(HOST_OUT)/test_theme_tokens \
              $(HOST_OUT)/test_widget $(HOST_OUT)/test_deskd_core

.PHONY: help all test check check-fonts check-qemu platform-test \
        ewokos nsh-native deploy-rootfs deploy-image deploy-apps run verify clean distclean

help:
	@echo "ewokos-desktop targets:"
	@echo "  make test            Run C unit tests (geometry, protocol, dui_draw, theme)"
	@echo "  make check           Compile C unit tests with strict -Werror"
	@echo "  make check-fonts     Validate deploy/fonts.json against assets & base rootfs"
	@echo "  make platform-test   Run cargo test for nsh-platform-ewokos (GUI pipeline)"
	@echo "  make ewokos          Cross-compile EwokOS aarch64 binaries (deskd, xdeskd, nsh, taskmgr, deskhold)"
	@echo "  make nsh-native      Force-rebuild unified pure-EwokOS /bin/nsh runtime"
	@echo "  make deploy-image    Build/update EwokOS disk image -> $(DISK_IMG) (fast incremental when bins unchanged)"
	@echo "  make deploy-apps     Instant in-place sync of apps/ and deploy/ configs into $(DISK_IMG)"
	@echo "  make verify          Run test + check-fonts + platform-test + ewokos"
	@echo "  make run             Boot EwokOS in QEMU (uses $(DISK_IMG))"
	@echo "  make clean           Remove build/"
	@echo "  make distclean       Remove build/ and Rust target/"

all: $(OBJS)

$(HOST_OUT):
	mkdir -p $(HOST_OUT)

$(HOST_OUT)/desk_%.o: $(PROTO_DIR)/src/desk_%.c $(PROTO_DIR)/include/desk/*.h | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) $(PROTO_INC) -c $< -o $@

$(HOST_OUT)/test_geometry: tests/test_geometry.c $(HOST_OUT)/desk_geometry.o | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) $(PROTO_INC) tests/test_geometry.c $(HOST_OUT)/desk_geometry.o -o $@

$(HOST_OUT)/test_protocol: tests/test_protocol.c $(OBJS) | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) $(PROTO_INC) tests/test_protocol.c $(OBJS) -o $@

$(HOST_OUT)/dui_draw.o: $(LIBDUI_DIR)/src/dui_draw.c $(LIBDUI_DIR)/include/dui/dui_draw.h $(PROTO_DIR)/include/desk/theme.h | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) -c $< -o $@

$(HOST_OUT)/test_theme: tests/test_theme.c $(HOST_OUT)/dui_draw.o | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) tests/test_theme.c $(HOST_OUT)/dui_draw.o -lm -o $@

$(HOST_OUT)/dui_theme.o: $(LIBDUI_DIR)/src/dui_theme.c $(LIBDUI_DIR)/include/dui/theme.h $(LIBDUI_DIR)/include/dui/font.h | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) -Wno-sign-conversion -DDUID_HOST=1 $(DUI_INC) -c $< -o $@

$(HOST_OUT)/test_theme_tokens: tests/test_theme_tokens.c $(HOST_OUT)/dui_theme.o | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) -Wno-sign-conversion $(DUI_INC) tests/test_theme_tokens.c $(HOST_OUT)/dui_theme.o -o $@

$(HOST_OUT)/desk_widget.o: native/deskd/desk_widget.c native/deskd/desk_widget.h $(LIBDUI_DIR)/include/dui/dui_draw.h $(PROTO_DIR)/include/desk/theme.h | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) -Inative/deskd -c $< -o $@

$(HOST_OUT)/test_widget: tests/test_widget.c $(HOST_OUT)/desk_widget.o $(HOST_OUT)/dui_draw.o | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) -Wno-sign-conversion -Wno-implicit-int-float-conversion $(DUI_INC) -Inative/deskd tests/test_widget.c $(HOST_OUT)/desk_widget.o $(HOST_OUT)/dui_draw.o -lm -o $@

$(HOST_OUT)/desk_ring.o: native/deskd/desk_ring.c native/deskd/desk_ring.h $(PROTO_DIR)/include/desk/*.h | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) $(PROTO_INC) -Inative/deskd -c $< -o $@

$(HOST_OUT)/desk_policy.o: native/deskd/desk_policy.c native/deskd/desk_policy.h $(PROTO_DIR)/include/desk/*.h | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) $(PROTO_INC) -Inative/deskd -c $< -o $@

$(HOST_OUT)/test_deskd_core: tests/test_deskd_core.c $(HOST_OUT)/desk_ring.o $(HOST_OUT)/desk_policy.o $(OBJS) | $(HOST_OUT)
	$(CC) $(CFLAGS) $(WARN) $(PROTO_INC) -Inative/deskd tests/test_deskd_core.c $(HOST_OUT)/desk_ring.o $(HOST_OUT)/desk_policy.o $(OBJS) -o $@

test: $(TESTS)
	./$(HOST_OUT)/test_geometry
	./$(HOST_OUT)/test_protocol
	./$(HOST_OUT)/test_theme
	./$(HOST_OUT)/test_theme_tokens
	./$(HOST_OUT)/test_widget
	./$(HOST_OUT)/test_deskd_core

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
	rm -rf $(BUILD)

distclean: clean
	rm -rf target

# ---------------------------------------------------------------------------
# Rust platform GUI pipeline tests (platform/)
# ---------------------------------------------------------------------------
CARGO ?= cargo

platform-test:
	$(CARGO) test -p nsh-platform-ewokos
	$(CARGO) test -p nsh-ewokos-runtime --lib

# ---------------------------------------------------------------------------
# EwokOS aarch64 cross build
# ---------------------------------------------------------------------------
# Point EWOKOS_DIR at your local EwokOS checkout (defaults to sibling ../ewokos).
# Point EWOK_TC at the bin/ directory of arm-gnu-toolchain (aarch64-none-elf),
# or put aarch64-none-elf-gcc on your PATH.
EWOKOS_DIR  ?= ../ewokos
EWOKOS_DIR  := $(abspath $(EWOKOS_DIR))
EWOKOS_SDK  ?= $(EWOKOS_DIR)/system/build_aarch64/virt
EWOKOS_SDK  := $(abspath $(EWOKOS_SDK))
EWOK_TC     ?= $(patsubst %/,%,$(dir $(shell command -v aarch64-none-elf-gcc 2>/dev/null)))
EWOK_CC     ?= $(if $(EWOK_TC),$(EWOK_TC)/aarch64-none-elf-gcc,aarch64-none-elf-gcc)
EWOK_LD     ?= $(if $(EWOK_TC),$(EWOK_TC)/aarch64-none-elf-ld,aarch64-none-elf-ld)
EWOK_AR     ?= $(if $(EWOK_TC),$(EWOK_TC)/aarch64-none-elf-ar,aarch64-none-elf-ar)
EWOK_OUT     = $(BUILD)/ewokos/aarch64
EWOK_OBJ     = $(EWOK_OUT)/obj
EWOK_INC     = -I$(EWOKOS_SDK)/include \
               -I$(PROTO_DIR)/include -I$(PROTO_DIR)/include/desk \
               -I$(LIBDESK_DIR)/include -I$(LIBDUI_DIR)/include
EWOK_CFLAGS  = -march=armv8-a -Wall -Wextra -fPIC \
	-fno-builtin-memcpy -fno-builtin-memmove -fno-builtin-memset \
	-Wno-unused-parameter -Wno-incompatible-pointer-types \
	-Wno-int-conversion -Wno-implicit-function-declaration \
	-mno-outline-atomics -std=gnu11 -D__ewokos__=1 -DARCH_BOOST -O3 \
	$(EWOK_INC)
EWOK_LDLIB      = -L$(EWOKOS_SDK)/lib
EWOK_LIBC       = --start-group -lewoksys -lc -lgloss -lopenlibm --end-group
EWOK_GRAPH_LIBS = -ldisplayman -ldisplay -lgraph -lfont -lfreetype -liconbuf \
	-lg2dclient -lpng -ljpeg -lgif -ltga -lsvg -lz -lopenlibm -lkeyb -lmouse \
	-lbsp -larch_virt -ltinyjson

HOST_RF_IMG ?= $(EWOKOS_DIR)/porting.qemu/system/root_aarch64.img
HOST_RF_IMG := $(abspath $(HOST_RF_IMG))
E2FSPROGS   ?= $(shell for d in /opt/homebrew/opt/e2fsprogs/sbin /usr/local/opt/e2fsprogs/sbin /sbin /usr/sbin; do [ -x "$$d/debugfs" ] && { echo "$$d"; break; }; done)

export EWOKOS_DIR EWOKOS_SDK HOST_RF_IMG EWOK_TC E2FSPROGS

# Every C source compiles to $(EWOK_OBJ)/<same path>.o; a component is the
# objects of its directory, so adding a .c file needs no Makefile edit.
ewok_objs = $(patsubst %.c,$(EWOK_OBJ)/%.o,$(wildcard $(1)/*.c))

PROTO_OBJS   = $(call ewok_objs,$(PROTO_DIR)/src)
LIBDESK_OBJS = $(call ewok_objs,$(LIBDESK_DIR)/src)
LIBDUI_OBJS  = $(call ewok_objs,$(LIBDUI_DIR)/src)
DESKD_OBJS   = $(call ewok_objs,native/deskd)

EWOK_HEADERS = $(wildcard $(PROTO_DIR)/include/desk/*.h \
	$(LIBDESK_DIR)/include/desk/*.h \
	$(LIBDUI_DIR)/include/*.h $(LIBDUI_DIR)/include/dui/*.h \
	native/deskd/*.h native/xdeskd/*.h native/media/*.h)

$(EWOK_OBJ)/%.o: %.c $(EWOK_HEADERS)
	@mkdir -p $(dir $@)
	$(EWOK_CC) $(EWOK_CFLAGS) -c $< -o $@

$(EWOK_OUT):
	mkdir -p $(EWOK_OUT)

$(EWOK_OUT)/libdesk.a: $(PROTO_OBJS) $(LIBDESK_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^

$(EWOK_OUT)/libdui.a: $(LIBDUI_OBJS) | $(EWOK_OUT)
	$(EWOK_AR) rcs $@ $^

EWOK_LINK = $(EWOK_LD) -Ttext=100

$(EWOK_OUT)/deskd: $(DESKD_OBJS) $(PROTO_OBJS) $(EWOK_OUT)/libdui.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/fbdisplayd: $(call ewok_objs,native/fbdisplayd) | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/deskhold: $(call ewok_objs,native/deskhold) | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_LIBC)

$(EWOK_OUT)/taskmgr: $(call ewok_objs,native/taskmgr) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/xdeskd: $(call ewok_objs,native/xdeskd) $(EWOK_OUT)/libdesk.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/audiod: $(call ewok_objs,native/audiod) | $(EWOK_OUT)
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_LIBC)

$(EWOK_OUT)/desk-audio: $(EWOK_OBJ)/native/media/desk_audio.o $(EWOK_OUT)/libdesk.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) -lminimp3 $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/desk-video: $(EWOK_OBJ)/native/media/desk_video.o $(EWOK_OUT)/libdesk.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) -lminimp3 $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

$(EWOK_OUT)/desk-3d: $(EWOK_OBJ)/native/media/desk_3d.o $(EWOK_OUT)/libdesk.a
	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)

NSH_FEATURES ?= profile-slim
NSH_SRCS := $(shell find nsh/runtime nsh/platform/src -type f \( -name '*.rs' -o -name '*.c' -o -name '*.h' -o -name '*.ld' -o -name '*.syms' -o -name '*.sh' -o -name 'Cargo.toml' \) 2>/dev/null) \
            nsh/platform/build.rs nsh/platform/Cargo.toml deploy/assets/fonts/SarasaMonoSC-Regular.ttf \
            Cargo.toml Cargo.lock scripts/build-nsh-native.sh

NSH_PRECOMPILE_BIN := target/release/nsh-precompile
NSH_PRECOMPILE_SRCS := nsh/precompile/Cargo.toml nsh/precompile/src/main.rs Cargo.toml Cargo.lock

$(NSH_PRECOMPILE_BIN): $(NSH_PRECOMPILE_SRCS)
	cargo build --release -p nsh-precompile

# Track requested NSH_FEATURES so switching e.g. `make deploy-image NSH_FEATURES=profile-full`
# automatically triggers a rebuild of `/bin/nsh` without needing `FORCE_NSH=1`.
$(EWOK_OUT)/.nsh-features.req: FORCE | $(EWOK_OUT)
	@printf '%s' "$(NSH_FEATURES)" | cmp -s - $@ 2>/dev/null || printf '%s' "$(NSH_FEATURES)" > $@

.PHONY: FORCE
FORCE:

$(EWOK_OUT)/nsh: $(NSH_SRCS) $(EWOK_OUT)/.nsh-features.req $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a
	NSH_FEATURES="$(NSH_FEATURES)" EWOKOS_SDK=$(EWOKOS_SDK) EWOK_TC=$(EWOK_TC) ./scripts/build-nsh-native.sh

nsh-native: $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a
	FORCE_NSH=1 NSH_FEATURES="$(NSH_FEATURES)" EWOKOS_SDK=$(EWOKOS_SDK) EWOK_TC=$(EWOK_TC) ./scripts/build-nsh-native.sh

EWOK_BINS = fbdisplayd deskd xdeskd audiod nsh deskhold taskmgr desk-audio desk-video desk-3d
ewokos: $(addprefix $(EWOK_OUT)/,$(EWOK_BINS))

# ---------------------------------------------------------------------------
# Deployment staging & disk image (all outputs under build/deploy/)
# ---------------------------------------------------------------------------
# Auto-discover every app directory under apps/ that contains nsh.json.
NSH_APPS ?= $(patsubst apps/%/nsh.json,%,$(wildcard apps/*/nsh.json))

$(BASE_ROOTFS)/.stamp: $(HOST_RF_IMG)
	rm -rf $(BASE_ROOTFS)
	mkdir -p $(BASE_ROOTFS)
	$(E2FSPROGS)/debugfs -R "rdump / $(BASE_ROOTFS)" $(HOST_RF_IMG) >/dev/null 2>&1
	@# /sbin/init must never fall back to the legacy X / startx stack:
	@# init0.rd parks on /bin/deskhold, so drop /etc/init.rd and init1..7.rd.
	@for n in "" 1 2 3 4 5 6 7; do \
		f=$(BASE_ROOTFS)/etc/init$$n.rd; \
		if [ -e "$$f" ]; then rm -f "$$f"; echo "removed legacy init script: $$f"; fi; \
	done
	@touch $@

deploy-rootfs: ewokos $(NSH_PRECOMPILE_BIN)
	rm -rf $(OVERLAY)
	mkdir -p $(OVERLAY)/drivers/virt $(OVERLAY)/bin $(OVERLAY)/etc/desk/themes $(OVERLAY)/etc/desk/user-themes \
		$(OVERLAY)/usr/system/fonts $(OVERLAY)/usr/system/wallpapers \
		$(OVERLAY)/apps
	cp deploy/assets/fonts/SarasaMonoSC-Regular.ttf $(OVERLAY)/usr/system/fonts/
	@for f in deploy/assets/wallpapers/*.jpg deploy/assets/wallpapers/*.jpeg deploy/assets/wallpapers/*.png; do \
		[ -f "$$f" ] && cp "$$f" "$(OVERLAY)/usr/system/wallpapers/" || true; \
	done
	cp $(EWOK_OUT)/fbdisplayd $(OVERLAY)/drivers/virt/fbdisplayd
	cp $(EWOK_OUT)/deskd $(EWOK_OUT)/xdeskd $(EWOK_OUT)/audiod $(OVERLAY)/drivers/
	cp $(addprefix $(EWOK_OUT)/,nsh deskhold taskmgr desk-audio desk-video desk-3d) $(OVERLAY)/bin/
	./scripts/stage-media.sh "$(OVERLAY)/usr/media"
	@if [ -d "apps/shared" ]; then \
		mkdir -p "$(OVERLAY)/apps/shared"; \
		for f in apps/shared/*.tsx apps/shared/*.ts apps/shared/*.jsx apps/shared/*.js; do \
			case "$$f" in *.test.*|*'*'*) continue ;; esac; \
			if [ -f "$$f" ]; then cp "$$f" "$(OVERLAY)/apps/shared/"; fi; \
		done; \
	fi
	@for app in $(NSH_APPS); do \
		mkdir -p "$(OVERLAY)/apps/$$app"; \
		for f in apps/$$app/*.tsx apps/$$app/*.ts apps/$$app/*.jsx apps/$$app/*.js apps/$$app/nsh.json; do \
			case "$$f" in *.test.*|*'*'*) continue ;; esac; \
			if [ -f "$$f" ]; then cp "$$f" "$(OVERLAY)/apps/$$app/"; fi; \
		done; \
		if [ -d "apps/$$app/assets" ]; then cp -R "apps/$$app/assets" "$(OVERLAY)/apps/$$app/"; fi; \
	done
	./$(NSH_PRECOMPILE_BIN) "$(OVERLAY)/apps"
	cp deploy/init0.rd $(OVERLAY)/etc/init0.rd
	cp deploy/desk.json deploy/display.json $(OVERLAY)/etc/
	cp deploy/fonts.json deploy/shell.json deploy/theme.json deploy/session.json deploy/apps.json $(OVERLAY)/etc/desk/
	cp deploy/themes/*.json $(OVERLAY)/etc/desk/themes/
	chmod 777 $(OVERLAY)/etc/desk $(OVERLAY)/etc/desk/user-themes
	chmod 666 $(OVERLAY)/etc/desk/theme.json $(OVERLAY)/etc/desk/fonts.json $(OVERLAY)/etc/desk/session.json
	chmod 755 $(OVERLAY)/etc/desk/themes $(OVERLAY)/drivers/virt/fbdisplayd $(OVERLAY)/drivers/deskd $(OVERLAY)/drivers/xdeskd $(OVERLAY)/drivers/audiod $(addprefix $(OVERLAY)/bin/,nsh deskhold taskmgr desk-audio desk-video desk-3d)
	@echo "staged $(OVERLAY)"

# Fast-path: when $(DISK_IMG) already exists and no binary/font/wallpaper/base-image
# changed since the last full build, patch /apps/* and /etc/desk/* in-place (< 0.2s).
# Otherwise clone the cached $(BASE_ROOTFS) (APFS CoW on macOS) and run mke2fs.
deploy-image: ewokos $(BASE_ROOTFS)/.stamp
	@need_full=0; \
	if [ "$${FORCE_FULL_IMAGE:-0}" = "1" ] || [ ! -f "$(DISK_IMG)" ] || [ ! -f "$(BINS_STAMP)" ]; then \
		need_full=1; \
	else \
		for f in $(addprefix $(EWOK_OUT)/,$(EWOK_BINS)) \
		         deploy/assets/fonts/SarasaMonoSC-Regular.ttf \
		         deploy/assets/wallpapers/*.jpg \
		         deploy/assets/wallpapers/*.jpeg \
		         deploy/assets/wallpapers/*.png \
		         $(BASE_ROOTFS)/.stamp; do \
			if [ -e "$$f" ] && [ "$$f" -nt "$(BINS_STAMP)" ]; then \
				need_full=1; break; \
			fi; \
		done; \
	fi; \
	if [ "$$need_full" = "0" ]; then \
		E2FSPROGS="$(E2FSPROGS)" NSH_APPS="$(NSH_APPS)" ./scripts/sync-image-apps.sh "$(DISK_IMG)"; \
	else \
		$(MAKE) --no-print-directory deploy-rootfs && \
		rm -rf $(STAGE) && \
		mkdir -p $(DEPLOY_OUT) && \
		(cp -cR $(BASE_ROOTFS) $(STAGE) 2>/dev/null || cp -R $(BASE_ROOTFS) $(STAGE)) && \
		rm -f $(STAGE)/.stamp && \
		cp -R $(OVERLAY)/. $(STAGE)/ && \
		chmod 777 $(STAGE)/etc/desk $(STAGE)/etc/desk/user-themes && \
		chmod 666 $(STAGE)/etc/desk/theme.json $(STAGE)/etc/desk/fonts.json $(STAGE)/etc/desk/session.json && \
		chmod 755 $(STAGE)/etc/desk/themes && \
		if [ ! -x $(STAGE)/bin/deskhold ]; then \
			echo "ERROR: /bin/deskhold missing in $(STAGE)" >&2; exit 1; fi && \
		if ! grep -q '^@/bin/deskhold$$' $(STAGE)/etc/init0.rd; then \
			echo "ERROR: /etc/init0.rd does not end with @/bin/deskhold" >&2; exit 1; fi && \
		rm -f $(DISK_IMG) && \
		$(E2FSPROGS)/mke2fs -q -t ext3 -b 4096 -I 128 -d $(STAGE) -F $(DISK_IMG) 1024M && \
		rm -rf $(STAGE) $(OVERLAY) && \
		if $(E2FSPROGS)/debugfs -R "stat /etc/init.rd" $(DISK_IMG) 2>/dev/null | grep -q 'Inode:'; then \
			echo "ERROR: /etc/init.rd exists in the built image" >&2; exit 1; fi && \
		$(E2FSPROGS)/debugfs -R "cat /etc/init0.rd" $(DISK_IMG) 2>/dev/null \
			| grep -E 'deskd|xdeskd|/bin/nsh|netd' | sed 's/^/image init0.rd: /' && \
		touch $(BINS_STAMP) && \
		echo "built $(DISK_IMG) (full)"; \
	fi

deploy-apps:
	@if [ -f "$(DISK_IMG)" ]; then \
		E2FSPROGS="$(E2FSPROGS)" NSH_APPS="$(NSH_APPS)" ./scripts/sync-image-apps.sh "$(DISK_IMG)"; \
	else \
		$(MAKE) --no-print-directory deploy-image; \
	fi

run:
	scripts/run-qemu.sh

verify: test check-fonts check-qemu platform-test ewokos
	@echo "all checks passed"
