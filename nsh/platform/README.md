# `nsh/platform/` — `nsh-platform-ewokos`

Shared Native Shell pixel-GUI platform library for EwokOS.

Used directly on-device by `nsh/runtime/` (`/bin/nsh`) and verified on the host by `make platform-test` (`tests/gui_pipeline.rs`). Core NSH workspace crates (`../ewokos-nsh`) are declared once in the root `Cargo.toml`.

## Modules

| File | Responsibility |
|---|---|
| `src/host.rs` | `DEFAULT_FONT_SCALE`, `ewokos_environment`, `ewokos_environment_with_scale` |
| `src/tree.rs` | Retained `ViewTree` driven by `nsh_engine::MountSink` (Taffy pixel frames & transforms) |
| `src/paint.rs` | Display-list encoder (`PaintedFrame`: `rect`, gradients, `shadow`, `clip_push/pop`, `text`, `image`) |
| `src/raster.rs` | Image/SVG decoding (PNG/JPEG/GIF/WebP/SVG) and in-memory ARGB strip table (`ImageTable`) |
| `src/text.rs` | Pixel `TextEngine` (`EwokTextEngine`) measuring with the same TrueType font as `libdui` |
| `src/input.rs` | Hit-testing, hover/press/focus, scrolling, keyboard shortcuts, and `<TextInput>` editing |
| `src/windows.rs` | `<Window>` surface model (`Role`, `Surface`, `Surfaces`, geometry, `closeOnBlur`) |
| `src/services.rs` | `ewok.*` service table (`SERVICES`, `ServiceRequest`, `register`) |
| `src/nsp.rs` | Display-list op builders and input/display value types (`DisplayInfo`, `PointerAction`, `KeyAction`, `WireModifiers`) |

## Tests

```sh
make platform-test      # = cargo test -p nsh-platform-ewokos
```

Covers color/op formatting, TrueType text metrics, and end-to-end GUI pipeline tests for all 7 apps (`desktop`, `finder`, `music`, `video`, `studio3d`, `settings`, `hello`).
