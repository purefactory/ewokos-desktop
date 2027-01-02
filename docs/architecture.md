# Architecture

`desktop` (`ewokos/projects/nshdesk`) provides the complete native desktop stack for EwokOS (AArch64): the compositor (`deskd`), zero-copy X compatibility bridge (`xdeskd`), native Subsurface media/3D engines, the unified on-device NSH multi-app runtime (`/bin/nsh`), and all desktop applications. The multi-stream audio mixer (`audiod`) is a hardware-independent system service provided by the EwokOS base system (`system/gui/drivers/audiod`, installed as `/drivers/audiod`).

## 1. System Layers

![EwokOS Desktop System Architecture](architecture.svg)

### Design Invariants

- **`deskd` knows nothing about any shell.** The desktop shell is simply an ordinary NSH app (`/apps/desktop`) launched by `/etc/init0.rd` using `desktop`, `panel`, and `popup` window roles. Replacing the shell requires zero changes to `deskd` or `nsh/runtime`.
- **Declarative app boundary.** NSH apps interact with the OS exclusively through NSH primitives and `ewok.*` host services; they never link `libdesk` directly.
- **Single-process multi-app residency.** All NSH apps run inside one `/bin/nsh --daemon` process as isolated `AppInstance` units (each with its own QuickJS VM, `ViewTree`, and capability policy), sharing code pages, TrueType font metrics, and the `/dev/desk` connection. Running `/bin/nsh <app>` from a shell delegates automatically to the resident daemon via `/tmp/nsh.queue` (use `--standalone` to force an isolated process).
- **Zero-copy Subsurface pipeline.** High-frame-rate audio visualizers, video playback, and 3D scenes are rendered by dedicated native C engines (`desk-audio`, `desk-video`, `desk-3d`) straight into Desk Protocol v1.0 Subsurface double-buffered swapchains attached to their parent NSH window geometry.
- **Isolated X compatibility.** `xdeskd` mounts `/dev/x` as a standalone driver and exposes `desk_surface_t.shm_id` directly as `ws_g_shm_id`, keeping legacy X support completely outside `deskd`.

## 2. Directory Layout

```text
drivers/              IPC device drivers (/drivers/* -> /dev/*)
  deskd/              Compositor & minimal window manager (/drivers/deskd -> /dev/desk)
  xdeskd/             Zero-copy /dev/x -> /dev/desk bridge (/drivers/xdeskd)
  fbdisplayd/         QEMU virt framebuffer display driver (/drivers/virt/fbdisplayd)
sbin/                 System daemons & boot supervisors (/sbin/*)
  deskhold/           Boot-hold & nsh-zygote supervisor (/sbin/deskhold)
  deskvncd/           Native RFB/VNC server (/sbin/deskvncd)
  cpuboost/           Board CPU frequency boost helper (/sbin/cpuboost)
bin/                  User CLI tools, media engines & compiler (/bin/*)
  ewok/               Unified system control CLI (/bin/ewok)
  media/              Native Subsurface engines: desk_audio.c, desk_video.c, desk_3d.c, ewok_pcm.h
  taskmgr/            Native Task Manager (/bin/taskmgr)
  tcc/                Tiny C Compiler (/bin/tcc + /bin/cc)
libs/
  protocol/           Desk Protocol headers (include/desk/*.h, single source of truth) & helpers
  libdesk/            Client library for /dev/desk (connection, SHM surfaces, subsurfaces, windows, events)
  libdui/             SDF drawing primitives, TrueType fonts, theme loader, NEON SIMD helpers
nsh/
  platform/           nsh-platform-ewokos: shared pixel-GUI library & host GUI pipeline tests
  runtime/            nsh-ewokos-runtime: on-device /bin/nsh binary & ewok_abi/ (musl-to-EwokOS shim)
  precompile/         Host TSX -> QuickJS bytecode (.nshb) precompiler
apps/                 Pure-NSH TSX app packages (deployed to /apps/<name>/); see apps/README.md
etc/                  Rootfs /etc/* config (init0.rd, desk.json, display.json, desk/*.json, desk/themes/)
usr/                  Rootfs /usr/* assets (system/{fonts,wallpapers,logo*.png}, media/{audio,video})
boards/               Pluggable board descriptors, firmware & overlays (virt, raspi-zero2w, ...)
patches/              Version-controlled upstream patch stack (patches/nsh/*.patch)
scripts/              build-nsh-native.sh, run-qemu.sh, stage-media.sh, sync-image-apps.sh, sync-nsh-patches.sh, check-fonts.py
tests/                Host C unit tests (geometry, protocol, SDF drawing, theme tokens, deskd core, ewok CLI)
docs/                 Architecture guide, Desk Protocol specification, CLI/app specs, theme token reference
```

The Rust workspace lives in the root `Cargo.toml` (`members = ["nsh/platform", "nsh/runtime", "nsh/precompile"]`), with NSH core crate dependencies centralized under `[workspace.dependencies]` (pointing to the `third_party/nsh` submodule, `https://github.com/longbridge/nsh`). Any minimal local patches to upstream NSH live under `patches/nsh/` and are applied idempotently via `make nsh-patches` (`scripts/sync-nsh-patches.sh`).

## 3. Boot & Runtime Flow

1. `/sbin/init` executes `/etc/init0.rd`, starting core drivers and mounting `/drivers/audiod` (`/dev/audio`), `/drivers/deskd` (`/dev/desk`), and `/drivers/xdeskd` (`/dev/x`), starts `/sbin/deskvncd`, and parks on `/sbin/deskhold`, which supervises `/bin/nsh --zygote` and the privileged desktop shell (`/bin/nsh --shell`).
2. `/bin/nsh` connects to `/dev/desk`, loads the shared system font (`SarasaMonoSC-Regular.ttf`) once, compiles `/apps/desktop/*.tsx` via embedded `oxc` (caching output in `/tmp/nsh-cache/`), and renders the desktop wallpaper, MenuBar, and Dock.
3. Launching an NSH app from the Dock, menu bar, or Finder is intercepted by `nsh/runtime/src/services.rs`, which spawns a new `AppInstance` in-process inside `/bin/nsh`. Launching a native binary (`/bin/taskmgr` or a legacy `/dev/x` app) spawns an independent process via `fork + proc_detach + execv`.
4. Changing a theme or desktop preference in **System Settings** (`/apps/settings`) persists `/etc/desk/theme.json` and `/etc/desk/shell.json`, writes `/tmp/desk-theme.txt` so `deskd` immediately hot-reloads window chrome tokens and repaints all open windows, and broadcasts `ewok.settings.changed` via `ewok.settings.broadcast` to every running NSH app.

## 4. Window Role Mapping (NSH → Desk Protocol v1.0)

| NSH `<Window>` Prop | Internal `Role` | `deskd` Window Type | Typical Usage |
|---|---|---|---|
| `kind="normal"` *(default)* | `Normal` | `NORMAL` (decorated) | Standard application windows |
| `kind="dialog"` | `Dialog` | `DIALOG` | About boxes, modal sheets |
| `kind="panel"` | `Panel` | `PANEL` (topmost, frameless) | MenuBar, Dock |
| `kind="popup"` | `Popup` | `POPUP` (pointer grab, dismiss on outside click) | Pull-down menus |
| `kind="overlay"` | `Overlay` | `OVERLAY` | Notifications, HUDs |
| `level="desktopIcon"` | `Desktop` | `DESKTOP` (bottom layer) | Wallpaper & desktop surface |

`transparent` marks non-opaque surfaces for per-pixel alpha compositing; `focusable={false}` prevents panels/popups from stealing keyboard focus; `taskbar={false}` excludes utility windows from `ewok.wm.windows`.

## 5. Performance Model

- **Local damage compositing & G2D offload:** `deskd` tracks up to 8 merged damage rectangles per frame. Rounded-corner SDF math runs only on the four corner arcs; opaque interior spans use direct row copies or `/dev/g2d` hardware acceleration. Display shape clipping (round / rounded-rect) uses precomputed scanline spans.
- **Zero-serialization NSH rendering:** `PaintedFrame` display lists and `ImageTable` raster strips pass directly in-memory to `libdui`, writing straight into `deskd` shared-memory surfaces.
- **Frame pacing:** Both main surfaces and native Subsurface swapchains pace presentation against `DESK_EVT_FRAME_DONE`, avoiding wasted render work.
- **Fast app iteration:** `make deploy-apps` updates `/apps/*` and `/etc/desk/*` inside `build/deploy/root_aarch64-desk.img` in-place via `debugfs` in under 0.2 seconds.

## 6. Extension Points

- **Add an NSH package:** Create `apps/<name>/package.json` with its `app`/`widget`/`service`/`skill` entities (see `docs/app-development-spec.md`), then run `make deploy-apps`.
- **Add an `ewok.*` host service:** Register its name in `nsh/platform/src/services.rs` and implement its handler in `nsh/runtime/src/services.rs`.
- **Add a system theme:** Drop a Theme Pack v3 JSON file extending `macos` or `win11` in `etc/desk/themes/<name>.json` (or install into `/etc/desk/user-themes/`), then run `make deploy-apps`.
