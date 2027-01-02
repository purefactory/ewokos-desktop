# desktop (`ewokos/projects/nshdesk`)

A native desktop environment subproject for **[EwokOS](https://github.com/MisaZhu/ewokos)** (AArch64), built around **Desk Protocol v1.0**.

It combines a damage-tracked C compositor (**`deskd`**), a CoreAudio-style multi-stream audio mixer (**`audiod`**, provided by the EwokOS base system at `system/gui/drivers/audiod`), a zero-copy X compatibility bridge (**`xdeskd`**), native Subsurface media & 3D engines, a unified resident multi-app [Native Shell (NSH)](https://nsh.dev/) runtime (**`/bin/nsh`**), and pure-TSX desktop applications — including the desktop shell, Finder, Music, Video, Studio 3D, and System Settings with live system-wide theme hot-reload.

No EwokOS kernel or upstream SDK source changes are required: `desktop` integrates directly into **`ewokos/projects/nshdesk`** (`make projs nshdesk`) via `projects/make.inc`, and also supports standalone image builds & QEMU development against a read-only EwokOS checkout.

---

## Screenshots

| Desktop Shell & About EwokOS | Studio 3D — GPU Subsurface (121 fps) |
| :---: | :---: |
| ![Desktop Shell and About EwokOS](docs/screenshots/about.png) | ![Studio 3D GPU Subsurface running at 121 fps](docs/screenshots/3d.png) |

| EwokOS Video Player (120/120 fps) | Native Task Manager (`/bin/taskmgr`) |
| :---: | :---: |
| ![EwokOS Video Player playing 120 fps clip](docs/screenshots/video.png) | ![EwokOS Native Task Manager](docs/screenshots/taskmanager.png) |

---

## Highlights

- **Decoupled Desktop Shell:** `deskd` has zero knowledge of docks, menu bars, or wallpapers. The desktop environment (`apps/desktop`) is an ordinary [NSH](https://nsh.dev/) app using `desktop`, `panel`, and `popup` window roles.
- **Single-Process Multi-App `/bin/nsh`:** All [NSH](https://nsh.dev/) applications share one resident AArch64 ELF binary, one `/dev/desk` connection, and one TrueType font engine. Multi-file `.tsx`/`.ts` apps compile natively on-device via pure-Rust `oxc` (cached under `/tmp/nsh-cache/`) and paint directly into `deskd` shared-memory surfaces via `libdui`.
- **Desk Protocol v1.0:** Freestanding C11 wire protocol supporting display shapes, damage-tracked surfaces, double-buffered zero-copy swapchains, Subsurface composition for 60–120 fps native video/audio/3D engines, and hardware `/dev/g2d` acceleration.
- **Live System-Wide Theming:** Two-tier architecture separating **Themes** (`macos`, `win11`, plus user-installed custom themes in `/etc/desk/user-themes/`) from 4 universal **Styles** (`dark`, `light`, `glass` with dark/light toggle, and `ar` monochrome HUD) plus custom accent colors. Switching themes or styles in **System Settings** hot-reloads `deskd` window chrome (titlebars, borders, shadows) and broadcasts live updates to the MenuBar, Dock/Taskbar, and every open application window.
- **Zero-Copy Legacy `/dev/x` Bridge:** `xdeskd` exposes `desk_surface_t.shm_id` directly as `ws_g_shm_id`, allowing unmodified EwokOS X applications to run natively on `deskd`.

---

## Architecture Overview

![EwokOS Desktop System Architecture](docs/architecture.svg)

See [`docs/architecture.md`](docs/architecture.md) for full details on boot flow, window roles, and performance design.

---

## Repository Structure

```text
desktop/             # Standalone repo (integrated in EwokOS as ewokos/projects/nshdesk)
├── drivers/         IPC device drivers (/drivers/* -> /dev/*)
│   ├── deskd/       Compositor & minimal window manager (/drivers/deskd -> /dev/desk)
│   ├── xdeskd/      Zero-copy /dev/x -> /dev/desk compatibility bridge (/drivers/xdeskd)
│   └── fbdisplayd/  QEMU virt framebuffer display driver (/drivers/virt/fbdisplayd)
├── sbin/            System daemons & boot supervisors (/sbin/*)
│   ├── deskhold/    Boot hold & nsh-zygote supervisor (/sbin/deskhold)
│   ├── deskvncd/    Native RFB/VNC server (/sbin/deskvncd)
│   └── cpuboost/    Board CPU frequency boost helper (/sbin/cpuboost)
├── bin/             User CLI tools, media engines & compiler (/bin/*)
│   ├── ewok/        System control CLI (/bin/ewok)
│   ├── media/       Native Subsurface engines (/bin/desk-audio, desk-video, desk-3d)
│   ├── taskmgr/     Native Task Manager (/bin/taskmgr)
│   └── tcc/         Tiny C Compiler (/bin/tcc + /bin/cc)
├── libs/            Shared C libraries: protocol/, libdesk/, libdui/
├── nsh/             Rust NSH workspace (platform/, runtime/ -> /bin/nsh, precompile/)
├── apps/            Pure-NSH TSX app packages (/apps/*)
├── etc/             Rootfs /etc/* config (init0.rd, desk.json, display.json, desk/*, desk/themes/)
├── usr/             Rootfs /usr/* static assets (system/{fonts,wallpapers,logo*.png}, media/*)
├── boards/          Pluggable board descriptors, firmware & overlays (virt, raspi-zero2w, ...)
├── patches/         Version-controlled upstream patch stack (patches/nsh/*.patch)
├── scripts/         Cross-compilation, QEMU launcher, media staging, image sync & checks
├── tests/           Host C unit tests (geometry, protocol, SDF drawing, theme tokens, CLI)
└── docs/            Architecture guide, Desk Protocol spec, CLI & app specs, theme tokens
```

All build outputs, caches, and disk images are written to `build/` and `target/` (both git-ignored).

---

## Build Environment & Requirements

### 1. Host Platform & Hardware Requirements

- **Primary tested host:** macOS (Apple Silicon / ARM64) with Hypervisor.framework (`accel=hvf`), Cocoa display, and CoreAudio backend.
- **Linux hosts:** Cross-compilation (`make verify deploy-image`) works directly on Linux (x86_64 or ARM64). When booting with `scripts/run-qemu.sh` on Linux, adjust `DISPLAY_OPT`, `AUDIO_OPT`, and `accel=` in `scripts/run-qemu.sh` (for example `-M virt,highmem=on,gic-version=3,accel=kvm -cpu host` on ARM64 Linux or `-M virt,highmem=on,gic-version=3 -cpu cortex-a72` with TCG on x86_64, plus `-display gtk` / `-audiodev pa,id=snd0`).
- **Memory:** **16 GB RAM recommended** (QEMU boots EwokOS with `-m 8192`, and the Rust release thin-LTO build of `/bin/nsh` uses ~4–6 GB peak RAM).
- **Disk space:** **≥ 5 GB free** for Rust `target/`, cross-compiled objects, and ext3 rootfs staging under `build/`.

### 2. Required Toolchain & Versions

| Component | Requirement | Tested Version | Purpose |
|---|---|---|---|
| **Rust & Cargo** | `>= 1.97` (Edition 2024, resolver 3) | `rustc 1.98.0` / `cargo 1.98.0` | Host GUI tests (`nsh-platform-ewokos`) & on-device `/bin/nsh` staticlib |
| **Rust Target** | `aarch64-unknown-linux-musl` | Installed via `rustup` | Cross-compiles `nsh-ewokos-runtime` without Linux `svc` syscalls |
| **Arm GNU Toolchain** | `aarch64-none-elf` (`14.x`) | `14.3.Rel1` (GCC `14.3.1`) | Cross-compiles C drivers, libraries, `ewok_abi`, and links all AArch64 ELFs (`gcc`, `ld`, `ar`, `objcopy`, `objdump`, `strip`) |
| **Host C Compiler & `libclang`** | Clang or GCC + `libclang` | Apple Clang 21 (Xcode CLT) | Strict `-Werror` C11 host unit tests & `bindgen` during `quickjs-jit-sys` build |
| **GNU Make** | `make` (`>= 3.81`) | macOS / GNU Make | Top-level build, verification, and image packaging |
| **e2fsprogs** | `debugfs`, `mke2fs` | `1.47.4` | Unpacking base ext3 image, building `root_aarch64-desk.img`, and `< 0.2s` hot-sync |
| **Python 3** | `>= 3.9` | `3.13.3` | Font manifest verification (`scripts/check-fonts.py`) |
| **QEMU** | `qemu-system-aarch64` (`>= 8.0`) | `11.1.3` | Booting the AArch64 desktop image (`ramfb`, `virtio-blk`, `virtio-tablet`, `virtio-sound`) |
| **FFmpeg** *(optional)* | `ffmpeg` | Any recent 6.x / 7.x | Only needed if transcoding sample `.mp4` clips via `MEDIA_SRC` |

### 3. Installing Host Tools

#### macOS (Apple Silicon / Intel via Homebrew)

```sh
# 1. Xcode Command Line Tools (provides cc, clang, libclang, make)
xcode-select --install

# 2. System tools
brew install e2fsprogs qemu python3
brew install ffmpeg   # optional: only needed if bundling sample videos via MEDIA_SRC

# 3. Rust toolchain + musl target (ensure rustc >= 1.97)
rustup target add aarch64-unknown-linux-musl

# 4. Arm GNU Toolchain (aarch64-none-elf)
# Download the official Arm GNU Toolchain tarball for your host from:
#   https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads
# Extract it anywhere (e.g. /opt/arm-gnu-toolchain-aarch64-none-elf) and either:
#   - add its bin/ directory to PATH, OR
#   - export EWOK_TC=/path/to/arm-gnu-toolchain/bin
```

#### Linux (Debian / Ubuntu)

```sh
sudo apt-get update
sudo apt-get install -y build-essential clang libclang-dev make python3 \
  e2fsprogs qemu-system-arm
# Optional (only for MEDIA_SRC video transcoding):
sudo apt-get install -y ffmpeg

rustup target add aarch64-unknown-linux-musl
# Download and extract Arm GNU Toolchain (aarch64-none-elf) from Arm Developer,
# then add its bin/ directory to PATH or export EWOK_TC=/path/to/arm-gnu-toolchain/bin.
```

### 4. Integration Layout (EwokOS `projects/nshdesk` vs. Standalone)

#### Mode A — Native EwokOS Subproject (`ewokos/projects/nshdesk`, recommended for `make projs`)

```text
ewokos/
├── kernel/
├── system/
└── projects/
    ├── Makefile      # Add `nshdesk` to DIRS
    ├── make.inc      # Auto-detected & included by nshdesk/Makefile
    └── nshdesk/      # This repository (git submodule, includes third_party/nsh)
```

From any EwokOS machine directory (e.g. `porting.qemu/system` or `hardwares/raspix/system`):

```sh
# Build & stage SDK libs (libdesk.a, libdui.a) + rootfs overlay without replacing /etc/init.rd
make projs nshdesk
make sd

# Or make Desktop the default boot session (/etc/init0.rd + /etc/display.json)
# and also install board-specific drivers (e.g. dynamic-resolution fbdisplayd / raspix drivers)
make projs nshdesk DESK_TAKEOVER_INIT=1 DESK_INSTALL_BOARD_DRIVERS=1
make sd

# Clean only nshdesk's objects, staged SDK libs, and staged rootfs entries
make clean projs nshdesk
```

When `../make.inc` is present, `nshdesk/Makefile` automatically switches to `PROJS_MODE=1`, inherits `ARCH`, `HW`, `SDK_DIR`, `BSP_LFLAGS`, and the cross toolchain, applies `patches/nsh/*.patch` onto `third_party/nsh`, stages `libdesk.a`/`libdui.a` + headers into `$(SDK_DIR)/{lib,include}`, and installs the overlay into `$(SDK_DIR)/rootfs`. It skips gracefully on non-`aarch64` targets or hosts missing `third_party/nsh` / Rust `>= 1.97` / `aarch64-unknown-linux-musl` so multi-arch `make projs` builds stay green for all EwokOS developers (pass `NSHDESK_STRICT=1` to fail hard instead).

#### Mode B — Standalone Sibling Checkout

```text
workspace/
├── ewokos/           # Pre-built EwokOS AArch64 checkout (https://github.com/MisaZhu/ewokos)
└── desktop/          # This repository (with third_party/nsh git submodule)
```

You can place `ewokos` anywhere on your machine — just point `EWOKOS_DIR` to it:

| Dependency | Default Location | How to Override |
|---|---|---|
| **[EwokOS](https://github.com/MisaZhu/ewokos)** (pre-built AArch64 `virt` SDK + QEMU kernel & base rootfs) | Auto-detected (`../..` under `ewokos/projects/nshdesk`, else `../ewokos`) | `export EWOKOS_DIR=/path/to/your/ewokos` (relative or absolute) |
| **nsh** ([longbridge/nsh](https://github.com/longbridge/nsh) core Rust crates) | Git submodule `third_party/nsh` (`git submodule update --init --recursive`) | Update `third_party/nsh` to a new upstream tag, run `make nsh-patches` (`patches/nsh/*.patch`), then `make platform-test && make nsh-native` |

Your EwokOS checkout (`$EWOKOS_DIR`) must already be built for **`aarch64/virt`** so these three read-only artifacts exist:

- `$EWOKOS_DIR/system/build_aarch64/virt/{include,lib}` — EwokOS AArch64 SDK headers & static libraries (`libewoksys`, `libdisplayman`, `libgraph`, `libg2dclient`, `libminimp3`, `libtinyjson`, etc.)
- `$EWOKOS_DIR/porting.qemu/kernel/kernel8.img` — AArch64 QEMU kernel image
- `$EWOKOS_DIR/porting.qemu/system/root_aarch64.img` — Base EwokOS ext3 rootfs image

---

## Configuration Reference

### Build & Runtime Environment Variables

All path variables accept either relative or absolute paths (`Makefile` and `scripts/build-nsh-native.sh` automatically resolve them to absolute paths before invoking Cargo or sub-scripts):

| Variable | Default | Description |
|---|---|---|
| `EWOKOS_DIR` | `../ewokos` | Root directory of your local EwokOS checkout |
| `EWOKOS_SDK` | `$EWOKOS_DIR/system/build_aarch64/virt` | Override EwokOS AArch64 SDK (`include/` and `lib/`) directly |
| `HOST_RF_IMG` | `$EWOKOS_DIR/porting.qemu/system/root_aarch64.img` | Override base EwokOS ext3 rootfs image path |
| `KERNEL` | `$EWOKOS_DIR/porting.qemu/kernel/kernel8.img` | Override QEMU AArch64 kernel image path |
| `EWOK_TC` | Auto-detected from `PATH` | `bin/` directory containing `aarch64-none-elf-{gcc,ld,ar,objcopy,objdump,strip}` |
| `E2FSPROGS` | Auto-detected (`/opt/homebrew/opt/e2fsprogs/sbin`, `/usr/local/opt/e2fsprogs/sbin`, `/sbin`, `/usr/sbin`) | Directory containing `debugfs` and `mke2fs` |
| `MEDIA_SRC` | *(unset / optional)* | Optional directory containing sample audio (`audio/*.mp3` or `mp3/*.mp3`) and video clips to stage into `/usr/media/` |
| `NSH_RUNTIME_FEATURES` | `tsx` | Cargo feature list passed when building `nsh-ewokos-runtime` |
| `FORCE_NSH` | `0` | Set `FORCE_NSH=1` to force re-running `objcopy` and re-linking `/bin/nsh` |
| `BOOT_TIMEOUT` | `45` | QEMU boot health watchdog timeout in seconds (`scripts/run-qemu.sh`) |
| `MAX_ATTEMPTS` | `3` | Maximum automatic QEMU retry attempts on unhealthy boot |
| `PROJS_MODE` | Auto (`1` if `../make.inc` exists, else `0`) | Enable EwokOS `projects/nshdesk` subproject mode (`include ../make.inc`) |
| `DESK_TAKEOVER_INIT` | `0` in `PROJS_MODE=1`, `1` standalone | When `1`, writes `/etc/init0.rd` & `/etc/display.json` to boot directly into Desktop (templates are always staged at `/etc/desk/{init0.rd,display.json}`) |
| `DESK_INSTALL_BOARD_DRIVERS` | `0` in `PROJS_MODE=1`, `1` standalone | When `1`, also installs board-specific drivers under `/drivers/$(HW)/` |
| `EWOKOS_FONT` | `usr/system/fonts/SarasaMonoSC-Regular.ttf` | Optional font override for host `nsh-platform-ewokos` tests |

### Desktop Configuration Files (`etc/` & `usr/`)

All runtime configuration lives under `etc/` (with static fonts, logos, wallpapers, and media under `usr/`) and is overlaid onto the rootfs during `make projs nshdesk`, `make deploy-image`, or `make deploy-apps`:

| File | Target Path in Image | Purpose |
|---|---|---|
| `etc/init0.rd` | `/etc/desk/init0.rd` (and `/etc/init0.rd` when `DESK_TAKEOVER_INIT=1`) | EwokOS boot sequence (`audiod`, `deskd`, `xdeskd`, `/sbin/deskvncd`, `/sbin/deskhold`) |
| `etc/display.json` | `/etc/desk/display.json` (and `/etc/display.json` when `DESK_TAKEOVER_INIT=1`) | Display resolution (`2752×2064` iPad Pro 13" landscape) and display shape (`RECT` / `ROUND` / `ROUNDED_RECT`) |
| `etc/desk.json` | `/etc/desk.json` | Compositor (`deskd`) configuration |
| `etc/desk/theme.json` | `/etc/desk/theme.json` | Active system theme & style selector (e.g. `{"theme":"macos","style":"dark"}`, persisted across boots) |
| `etc/desk/themes/*.json` | `/etc/desk/themes/*.json` | Built-in v3 theme packs (`macos.json`, `win11.json`), each supporting all 4 styles (`dark`, `light`, `glass`, `ar`) |
| `etc/desk/shell.json` | `/etc/desk/shell.json` | Pinned Dock apps, MenuBar preferences, and wallpaper selection |
| `etc/desk/fonts.json` | `/etc/desk/fonts.json` | System TrueType font families and role bindings |

---

## Step-by-Step Quickstart

### Step 1 — Configure Paths & Verify Your Environment

Export the path to your local EwokOS checkout (and `EWOK_TC` if `aarch64-none-elf-gcc` is not already in `PATH`):

```sh
export EWOKOS_DIR=/path/to/your/ewokos
export EWOK_TC=/path/to/arm-gnu-toolchain-aarch64-none-elf/bin   # optional if already on PATH
```

*(If EwokOS is checked out as a sibling directory `../ewokos` and `aarch64-none-elf-gcc` is on `PATH`, you can skip exporting these variables.)*

Quick sanity check before building:

```sh
rustc --version                                 # >= 1.97
rustup target list --installed | grep musl      # aarch64-unknown-linux-musl
"${EWOK_TC:+$EWOK_TC/}aarch64-none-elf-gcc" --version
ls "$EWOKOS_DIR/system/build_aarch64/virt/include" \
   "$EWOKOS_DIR/porting.qemu/kernel/kernel8.img" \
   "$EWOKOS_DIR/porting.qemu/system/root_aarch64.img"
```

### Step 2 — Run All Tests & Cross-Compile Native Binaries

```sh
cd desktop
make verify
```

This runs:
1. Strict `-Werror` C host unit tests (`test_geometry`, `test_protocol`, `test_theme`, `test_theme_tokens`)
2. Font manifest validation (`scripts/check-fonts.py`)
3. Rust GUI pipeline tests (`cargo test -p nsh-platform-ewokos`, covering all 7 [NSH](https://nsh.dev/) apps)
4. AArch64 cross-compilation of `deskd`, `xdeskd`, `/bin/nsh` (including `svc` instruction audit ensuring zero Linux syscalls), `taskmgr`, `deskhold`, `desk-audio`, `desk-video`, and `desk-3d` into `build/ewokos/aarch64/`

### Step 3 — Build the Bootable Desktop Disk Image

```sh
make deploy-image
```

This merges the read-only base EwokOS rootfs (`$HOST_RF_IMG`) with the desktop overlay (`drivers/`, `bin/`, `etc/init0.rd`, `etc/desk/`, `apps/`, fonts, wallpaper) into `build/deploy/root_aarch64-desk.img`.

> **Optional — Bundle sample audio/video files:**
> ```sh
> MEDIA_SRC=/path/to/your/media make deploy-image
> ```
> Any `*.mp3` files under `$MEDIA_SRC/audio` (or `$MEDIA_SRC/mp3`) and optional sample `.mp4` clips are staged into `/usr/media/` inside the image. If `MEDIA_SRC` is omitted, the image builds cleanly without sample media and all apps still launch normally.

### Step 4 — Boot the Desktop in QEMU

```sh
make run
```

This launches `qemu-system-aarch64` in a resizable Cocoa window. The guest defaults to `2752×2064` (the full 13" iPad Pro landscape panel at 2×). Cocoa fits the picture to the available area in both windowed and fullscreen modes (`zoom-to-fit=on`), without reserving a fixed titlebar inset. To start fullscreen, run `./scripts/run-qemu.sh --fullscreen`. The `2752×2000` windowed preset remains available in Settings → Display & Fonts.

When using RemoteDesk on iOS, enable **工具 → 沉浸模式** in the sidebar to send edge taps to the remote app instead of invoking the Mac menu bar or Dock. The boot watchdog verifies `deskd: mounted /dev/desk` on serial output (`/tmp/desk_serial.log`).

- Headless boot (for automated testing / QMP screendumps via `/tmp/desk_qmp.sock`):
  ```sh
  ./scripts/run-qemu.sh --headless
  ```

### Fast Iteration While Developing Apps or Themes

Whenever you edit TSX code under `apps/` or configuration/themes under `etc/` without changing C/Rust binaries:

```sh
make deploy-apps   # In-place ext3 hot-sync in < 0.2s (no full image rebuild)
make run
```

---

## Common `make` Targets

| Command | Description |
|---|---|
| `make` *(in `ewokos/projects/nshdesk`)* | Build & stage SDK (`libdesk.a`, `libdui.a`, headers) + rootfs overlay (`PROJS_MODE=1`) |
| `make install-sdk` | Stage `libdesk.a`, `libdui.a`, and `<desk/*.h>` / `<dui/*.h>` into `$(EWOKOS_SDK)` |
| `make install-rootfs TARGET_DIR=...` | Install desktop overlay into any EwokOS rootfs directory |
| `make verify` | Run C unit tests + font/QEMU/collision checks + Rust GUI tests + AArch64 cross-build |
| `make deploy-image` | Build `build/deploy/root_aarch64-desk.img` (auto-uses fast in-place sync if binaries are unchanged) |
| `make deploy-apps` | Hot-sync only `apps/` and `etc/` configs into an existing disk image (`< 0.2s`) |
| `make run` | Boot the desktop in QEMU (`scripts/run-qemu.sh`) |
| `make test` | Run host C unit tests with `-Werror` |
| `make platform-test` | Run `cargo test -p nsh-platform-ewokos` |
| `make ewokos` | Cross-compile all AArch64 binaries into `build/ewokos/aarch64/` |
| `make clean` | Remove `build/` (and staged SDK/rootfs entries when `PROJS_MODE=1`) |
| `make distclean` | Remove both `build/` and Rust `target/` |

---

## Documentation

- [`docs/architecture.md`](docs/architecture.md) — System layers, boot sequence, window role model, and performance design
- [`docs/desk-protocol.md`](docs/desk-protocol.md) — Desk Protocol v1.0 specification
- [`docs/theme-tokens.md`](docs/theme-tokens.md) — Theme token reference and live hot-reload contract
- [`apps/README.md`](apps/README.md) — Built-in [NSH](https://nsh.dev/) applications, authoring guide, and `ewok.*` host services
- [`nsh/platform/README.md`](nsh/platform/README.md) — `nsh-platform-ewokos` Rust crate overview
- [`nsh/runtime/README.md`](nsh/runtime/README.md) — On-device `/bin/nsh` multi-app runtime and ABI bridge
