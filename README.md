# ewokos-desktop

A native desktop environment for **[EwokOS](https://github.com/MisaZhu/ewokos)** (AArch64), built around **Desk Protocol v1.0**.

It combines a damage-tracked C compositor (**`deskd`**), a CoreAudio-style multi-stream audio mixer (**`audiod`**), a zero-copy X compatibility bridge (**`xdeskd`**), native Subsurface media & 3D engines, a unified resident multi-app [Native Shell (NSH)](https://nsh.dev/) runtime (**`/bin/nsh`**), and seven pure-TSX desktop applications — including the desktop shell, Finder, Music, Video, Studio 3D, and System Settings with live system-wide theme hot-reload.

No EwokOS kernel or upstream SDK source changes are required: `ewokos-desktop` builds cleanly against an existing EwokOS installation as a read-only SDK and overlays onto its rootfs image.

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
- **Live System-Wide Theming:** Shipped with `macos-dark`, `macos-light`, `apple-light`, `midnight-ocean`, and `emerald-noir` themes plus custom accent colors. Switching themes in **System Settings** hot-reloads `deskd` window chrome (titlebars, borders, shadows) and broadcasts live updates to the MenuBar, Dock, and every open application window.
- **Zero-Copy Legacy `/dev/x` Bridge:** `xdeskd` exposes `desk_surface_t.shm_id` directly as `ws_g_shm_id`, allowing unmodified EwokOS X applications to run natively on `deskd`.

---

## Architecture Overview

![EwokOS Desktop System Architecture](docs/architecture.svg)

See [`docs/architecture.md`](docs/architecture.md) for full details on boot flow, window roles, and performance design.

---

## Repository Structure

```text
ewokos-desktop/
├── apps/            Pure-NSH TSX applications (desktop, finder, music, video, studio3d, settings, hello)
├── nsh/             Rust NSH workspace
│   ├── platform/    nsh-platform-ewokos (shared pixel GUI engine + host GUI pipeline tests)
│   └── runtime/     nsh-ewokos-runtime (on-device /bin/nsh ELF + musl-to-EwokOS ewok_abi/)
├── native/          Native C drivers & system binaries
│   ├── deskd/       Compositor & minimal window manager (/drivers/deskd -> /dev/desk)
│   ├── audiod/      Multi-stream audio mixer driver (/drivers/audiod -> /dev/audio)
│   ├── xdeskd/      Zero-copy /dev/x -> /dev/desk compatibility bridge (/drivers/xdeskd)
│   ├── media/       Native Subsurface engines (/bin/desk-audio, desk-video, desk-3d)
│   ├── taskmgr/     Native Task Manager (/bin/taskmgr)
│   └── deskhold/    Boot hold helper (/bin/deskhold)
├── libs/            Shared C libraries: protocol/ (Desk Protocol v1.0 headers), libdesk/, libdui/
├── deploy/          Rootfs manifests (init0.rd, *.json), themes/, and static assets/ (font, wallpaper)
├── scripts/         Cross-compilation, QEMU launcher, media staging, fast image sync, font validation
├── tests/           Host C unit tests (geometry, protocol, SDF drawing, theme tokens)
└── docs/            Architecture guide & diagram, Desk Protocol spec, theme tokens, and screenshots/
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

### 4. External Repositories (Read-Only Dependencies)

`ewokos-desktop` depends on two companion checkouts. Recommended sibling layout:

```text
workspace/
├── ewokos/           # Pre-built EwokOS AArch64 virt checkout (https://github.com/MisaZhu/ewokos)
├── ewokos-nsh/       # NSH core Rust workspace (https://nsh.dev/, crates/nsh-{core,base,engine,bundler})
└── ewokos-desktop/   # This repository
```

You can place `ewokos` anywhere on your machine — just point `EWOKOS_DIR` to it:

| Dependency | Default Location | How to Override |
|---|---|---|
| **[EwokOS](https://github.com/MisaZhu/ewokos)** (pre-built AArch64 `virt` SDK + QEMU kernel & base rootfs) | `../ewokos` | `export EWOKOS_DIR=/path/to/your/ewokos` (relative or absolute) |
| **ewokos-nsh** ([NSH](https://nsh.dev/) core Rust crates) | `../ewokos-nsh` | Update `[workspace.dependencies]` and `[patch.crates-io]` paths in `Cargo.toml` |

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
| `EWOKOS_FONT` | `deploy/assets/fonts/SarasaMonoSC-Regular.ttf` | Optional font override for host `nsh-platform-ewokos` tests |

### Desktop Configuration Files (`deploy/`)

All runtime configuration lives under `deploy/` and is overlaid onto the rootfs image during `make deploy-image` or `make deploy-apps`:

| File | Target Path in Image | Purpose |
|---|---|---|
| `deploy/init0.rd` | `/etc/init0.rd` | EwokOS boot sequence (`audiod`, `deskd`, `xdeskd`, `/bin/nsh --daemon`, `deskhold`) |
| `deploy/display.json` | `/etc/display.json` | Display resolution (`2752×2064` iPad Pro 13" landscape) and display shape (`RECT` / `ROUND` / `ROUNDED_RECT`) |
| `deploy/desk.json` | `/etc/desk.json` | Compositor (`deskd`) configuration |
| `deploy/theme.json` | `/etc/desk/theme.json` | Active system theme selector (e.g. `macos-dark`, persisted across boots) |
| `deploy/themes/*.json` | `/etc/desk/themes/*.json` | Theme token definitions (`macos-dark`, `macos-light`, `apple-light`, `midnight-ocean`, `emerald-noir`) |
| `deploy/shell.json` | `/etc/desk/shell.json` | Pinned Dock apps, MenuBar preferences, and wallpaper selection |
| `deploy/fonts.json` | `/etc/desk/fonts.json` | System TrueType font families and role bindings |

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
cd ewokos-desktop
make verify
```

This runs:
1. Strict `-Werror` C host unit tests (`test_geometry`, `test_protocol`, `test_theme`, `test_theme_tokens`)
2. Font manifest validation (`scripts/check-fonts.py`)
3. Rust GUI pipeline tests (`cargo test -p nsh-platform-ewokos`, covering all 7 [NSH](https://nsh.dev/) apps)
4. AArch64 cross-compilation of `deskd`, `audiod`, `xdeskd`, `/bin/nsh` (including `svc` instruction audit ensuring zero Linux syscalls), `taskmgr`, `deskhold`, `desk-audio`, `desk-video`, and `desk-3d` into `build/ewokos/aarch64/`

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

Whenever you edit TSX code under `apps/` or configuration/themes under `deploy/` without changing C/Rust binaries:

```sh
make deploy-apps   # In-place ext3 hot-sync in < 0.2s (no full image rebuild)
make run
```

---

## Common `make` Targets

| Command | Description |
|---|---|
| `make verify` | Run C unit tests + font validation + Rust GUI pipeline tests + AArch64 cross-build |
| `make deploy-image` | Build `build/deploy/root_aarch64-desk.img` (auto-uses fast in-place sync if binaries are unchanged) |
| `make deploy-apps` | Hot-sync only `apps/` and `deploy/` configs into an existing disk image (`< 0.2s`) |
| `make run` | Boot the desktop in QEMU (`scripts/run-qemu.sh`) |
| `make test` | Run host C unit tests with `-Werror` |
| `make platform-test` | Run `cargo test -p nsh-platform-ewokos` |
| `make ewokos` | Cross-compile all AArch64 binaries into `build/ewokos/aarch64/` |
| `make clean` | Remove `build/` |
| `make distclean` | Remove both `build/` and Rust `target/` |

---

## Documentation

- [`docs/architecture.md`](docs/architecture.md) — System layers, boot sequence, window role model, and performance design
- [`docs/desk-protocol.md`](docs/desk-protocol.md) — Desk Protocol v1.0 specification
- [`docs/theme-tokens.md`](docs/theme-tokens.md) — Theme token reference and live hot-reload contract
- [`apps/README.md`](apps/README.md) — Built-in [NSH](https://nsh.dev/) applications, authoring guide, and `ewok.*` host services
- [`nsh/platform/README.md`](nsh/platform/README.md) — `nsh-platform-ewokos` Rust crate overview
- [`nsh/runtime/README.md`](nsh/runtime/README.md) — On-device `/bin/nsh` multi-app runtime and ABI bridge
