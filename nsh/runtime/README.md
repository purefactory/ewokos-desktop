# `nsh/runtime/` — Unified Pure-EwokOS Native NSH Runtime (`/bin/nsh`)

`nsh-ewokos-runtime` compiles the full NSH stack (`nsh-core` + `nsh-base` + `nsh-js` / QuickJS-NG + Taffy + `nsh-engine` + pure-Rust `oxc` `.tsx` compiler + `skrifa` + `resvg`) into **one unified AArch64 EwokOS ELF (`/bin/nsh`)** running multiple NSH apps inside a single resident daemon on `/dev/desk` (Desk Protocol v1.0).

## Highlights

- **Single resident multi-app daemon:** All NSH apps (`desktop`, `finder`, `music`, `video`, `studio3d`, `settings`, `hello`) share one `/bin/nsh` binary image, one `/dev/desk` connection, and one TrueType font engine.
- **Zero-copy direct shm rendering:** `PaintedFrame` ops and rasterized `ImageTable` strips render directly into `deskd` shared-memory surfaces via `libdui`.
- **On-device `.tsx` compilation:** Multi-file `.tsx`/`.ts` apps compile natively with pure-Rust `oxc` (`nsh_bundler::compile_module`) into QuickJS `Bundle.chunks`, cached by `(path, mtime, size)` in `/tmp/nsh-cache/`.
- **Zero EwokOS SDK changes:** Cross-compiles with Rust `aarch64-unknown-linux-musl`, rewrites ABI-divergent musl symbols via `ewok_abi/musl_redefine.syms`, bridges onto EwokOS Newlib + `libewoksys` (`ewok_abi/musl_shim.c`), and links with `ewok_abi/ewok_rust.ld`.

## Module Layout

| Path | Responsibility |
|---|---|
| `src/lib.rs` | C entry (`nsh_ewokos_main`), CLI flags (`--daemon`, `--standalone`, `--app-id`, `--self-test`), daemon delegation |
| `src/app_host.rs` | `MultiAppRuntime` + `AppInstance`: cooperative event loop, HID keymap, popup grab/dismiss, `/tmp/nsh.queue` IPC, broadcast events |
| `src/tsx_loader.rs` | `nsh.json` manifest & capability parser, recursive `.tsx`/`.ts` `oxc` compiler + `/tmp/nsh-cache/` mtime cache |
| `src/services.rs` | In-process `ewok.*` services (`fs.*`, `wm.*`, `display.info`, `gpu.info`, `window.background`, `subsurface.*`, `settings.broadcast`, `sys.launch`) |
| `src/surface_mgr.rs` | `DeskSurfaceSlot`: `deskd` shm surface & window lifecycle, resize, `FRAME_DONE` pacing, cached bilinear wallpapers |
| `src/renderer.rs` | Direct-to-shm `PaintedFrame` renderer via `libdui` |
| `src/desk_ffi.rs` | Safe Rust FFI wrappers over `ewok_abi/desk_bridge.c` |
| `ewok_abi/` | Linker script, musl↔EwokOS ABI shim, C bridge, entry point, and compatibility header |

## Build & Usage

```sh
make nsh-native       # builds build/ewokos/aarch64/nsh
make deploy-image     # packs /bin/nsh + /apps/* into build/deploy/root_aarch64-desk.img
make run              # boots EwokOS desktop in QEMU
```
