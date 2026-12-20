# `apps/` — EwokOS NSH Applications

This directory contains all pure-NSH desktop applications (including the desktop shell itself), written in TypeScript / TSX. Both `make deploy-image` and `make deploy-apps` automatically discover every subdirectory containing an `nsh.json` manifest and deploy it to `/apps/<name>/` inside the EwokOS disk image, where `/bin/nsh` compiles and executes it natively on-device.

## Built-In Applications

| Directory | `appId` | Description |
|---|---|---|
| `desktop/` | `desktop` | Desktop environment: wallpaper, MenuBar, Dock, pull-down menus, and About dialog (launched at boot by `/etc/init0.rd`) |
| `finder/` | `finder` | File manager (`ewok.fs.*`) and app launcher (double-click to launch both NSH and native EwokOS GUI apps) |
| `music/` | `music` | Audio player & real-time visualizer (Desk Protocol v1.0 Subsurface swapchain + `/dev/audio` mixer) |
| `video/` | `video` | High-frame-rate video player (Desk Protocol v1.0 Subsurface zero-copy swapchain) |
| `studio3d/` | `studio3d` | Real-time 3D showcase engine (Subsurface swapchain + camera, shading, and lighting inspector) |
| `settings/` | `settings` | System Settings: live themes & accent colors, wallpaper, MenuBar/Dock style, Display/G2D & font settings |
| `hello/` | `hello` | macOS HIG widget showcase (buttons, text input, scrolling, window resizing) |

All applications subscribe to `ewok.settings.changed` and update their interior palettes and accent colors live when the user changes themes in System Settings.

## Creating a New Application

1. Create `apps/<name>/nsh.json` and `apps/<name>/App.tsx`:
   ```json
   {
     "id": "com.ewokos.myapp",
     "name": "My App",
     "window": { "title": "My App", "width": 960, "height": 640 },
     "capabilities": {
       "windows": true,
       "host": ["ewok.fs.list", "ewok.fs.read"]
     }
   }
   ```
2. Hot-sync into the disk image:
   ```sh
   make deploy-apps
   ```
   Your app is immediately launchable from Finder under `/apps`, or you can pin it to the Dock in `deploy/shell.json`.

## Host Services (`ewok.*`)

Declared in `nsh/platform/src/services.rs` and implemented in-process in `nsh/runtime/src/services.rs`:

- `ewok.fs.list` / `ewok.fs.read` / `ewok.fs.write` — read/write EwokOS VFS (writes are sandboxed to `/etc/desk/*` and `/tmp/*`)
- `ewok.wm.subscribe` / `ewok.wm.{activate,minimize,maximize,restore,close}` — subscribe to and control windows
- `ewok.sys.launch` — launch an NSH app (reusing the resident `/bin/nsh` daemon) or a native ELF executable
- `ewok.display.info` / `ewok.gpu.info` — query display geometry, safe area, and `/dev/g2d` hardware acceleration status
- `ewok.window.background` — set a device-decoded wallpaper backing a window
- `ewok.subsurface.{attach,cmd,status,detach}` — manage native Subsurface media/3D engines
- `ewok.settings.broadcast` — broadcast `ewok.settings.changed` events across all running NSH apps
