# EwokOS Custom Theme Architecture & Theme Pack v2 Specification

> **Status**: Implemented across `libdui`, `deskd`, `nsh-ewokos-runtime`, `apps/shared`, `apps/desktop`, and `apps/settings`.
> **Compatibility**: 100% backward compatible with Theme Pack v1 (`deploy/themes/*.json` without `"schemaVersion"` or `"unit"`).

---

## 1. Architecture Overview (Single Source of Truth)

EwokOS unifies compositor window chrome (`deskd` / `libdui`), the desktop shell (`apps/desktop`), and all NSH applications (`apps/shared/theme.ts`) under one declarative Theme Pack format:

```
  /etc/desk/themes/<id>.json         (Built-in default themes — read-only, higher precedence)
  /etc/desk/user-themes/<id>.json    (User-installed custom themes — writable, cannot shadow built-ins)
                │
                ├──► C libdui (`dui_theme.c`) ──► `deskd` compositor
                │       • Atomic reload (keeps previous valid theme on error)
                │       • Automatic `unit: "pt"` -> 2x baseline geometry conversion
                │       • Parameterized window chrome (`left`/`right`, `traffic-light`/`caption`/`pill`)
                │
                └──► Rust `theme_registry.rs` (`ewok.theme.*` services)
                        • Discovery (`theme.list`), inheritance (`extends`), `seed` derivation
                        • Validation (schema, IDs, geometry bounds, WCAG contrast)
                        • Atomic install/uninstall/export into `/etc/desk/user-themes/`
                        • Enriches `ewok.settings.changed` with `resolvedTheme` for every NSH app
```

### Default Built-in Themes (Independent First-Class Packs)
All built-in themes live in `/etc/desk/themes/` (`deploy/themes/`):

| Theme ID | Display Name | Style | Window Chrome | Dock Layout |
|---|---|---|---|---|
| `macos-dark` | Dark (Graphite) | Dark | Left · Traffic Lights · Center title | Floating Pill · Dot |
| `apple-light` | Light (Silver) | Light | Left · Traffic Lights · Center title | Floating Pill · Dot |
| `midnight-ocean` | Midnight (Sapphire) | Dark | Left · Traffic Lights · Center title | Floating Pill · Dot |
| `emerald-noir` | Emerald (Forest) | Dark | Left · Traffic Lights · Center title | Floating Pill · Dot |
| `prism-glass` | Glass (Acrylic Blur) | Dark + Backdrop | Left · Traffic Lights · Center title | Floating Pill · Dot |
| `ar-green` | AR Pixel (Green HUD) | Monochrome HUD | Left · Mono Traffic Lights | Floating Pill · Dot |
| `windows-11-dark` | Windows 11 (Fluent Dark) | Dark (v2 `pt`) | Right · Caption (`─ □ ×`) · Left title | Full Taskbar · Pill Bar |

*(Note: `macos-light` is a hidden base preset inherited by `apple-light` via `"hidden": true`.)*

---

## 2. Two-Tier Storage & Security Rules

1. **Built-in directory**: `/etc/desk/themes/` (`<id>.json` or `<id>/theme.json`).
2. **User directory**: `/etc/desk/user-themes/` (`<id>.json` or `<id>/theme.json`).
3. **Precedence**: Built-in themes are always resolved first. User themes **cannot shadow** built-in theme IDs (`theme.install` rejects collisions with built-ins; `theme.uninstall` rejects built-ins).
4. **Strict ID grammar**: `^[a-z0-9][a-z0-9._-]{0,62}$` (max 63 chars, no `/`, `\`, or `..`). Enforced identically in C (`dui_theme_is_valid_id`) and Rust (`is_valid_theme_id`).
5. **Size & recursion limits**: Max JSON size `256 KiB`; max `extends` chain depth `4` with cycle detection.
6. **Atomic writes & loads**:
   - `theme.install` writes to a temporary file and atomically renames into `/etc/desk/user-themes/<id>.json`.
   - `dui_theme_load` parses into a staging table before swapping; invalid files preserve the previously active theme and return `DESK_ERR_INVAL`.

---

## 3. Theme Pack v2 JSON Schema

A v2 Theme Pack can be authored minimally (using `seed` + `chrome` + `shell`) or with explicit flat `tokens`. When installed via `ewok.theme.install`, the registry validates and materializes all derived tokens into the canonical `"unit": "pt"` `"tokens"` block so both C `libdui` and Rust/NSH read the exact same file with zero divergence.

```json
{
  "schemaVersion": 2,
  "unit": "pt",
  "name": "tokyo-night",
  "displayName": "Tokyo Night",
  "subtitle": "Custom · Indigo",
  "author": "User",
  "version": "1.0.0",
  "order": 1000,
  "extends": "macos-dark",
  "seed": {
    "colorScheme": "dark",
    "surface": "#1A1B26",
    "accent": "#7AA2F7",
    "success": "#9ECE6A",
    "warning": "#E0AF68",
    "danger": "#F7768E"
  },
  "chrome": {
    "buttonSide": "right",
    "buttonOrder": ["minimize", "maximize", "close"],
    "buttonStyle": "caption",
    "titleAlign": "left",
    "windowRadius": 8,
    "titlebarHeight": 32,
    "borderWidth": 1
  },
  "shell": {
    "dockStyle": "full-taskbar",
    "dockAlign": "center",
    "dockIndicator": "pill-bar",
    "dockRadius": 0,
    "menuBarStyle": "transparent"
  },
  "tokens": {
    "--bg-card": "#24283B"
  }
}
```

### 3.1 Coordinate Units (`"unit"`)
- **v2 (`"unit": "pt"`)**: All geometry tokens (`--win-radius`, `--title-h`, `--win-btn-w`, `--win-btn-h`, `--radius-card`, `--shell-dock-radius`, `--backdrop-radius`, etc.) are authored in **logical points (`pt`)**. C `libdui` automatically converts 2x-baseline geometry tokens (`× 2`) for `deskd`.
- **v1 (omitted or `"2x"`)**: Legacy behavior where `deskd` geometry tokens are authored at 2x baseline pixels (e.g. `"--title-h": "56px"` = `28pt`).

### 3.2 `seed` Auto-Derivation
Providing `"seed": { "colorScheme", "surface", "accent" }` automatically derives a complete, harmonious 40+ token palette:
- Surface hierarchy (`--bg-window`, `--bg-titlebar`, `--bg-sidebar`, `--bg-inspector`, `--bg-card`, `--bg-surface`, `--bg-control`, `--bg-control-hover`, `--bg-control-active`, `--bg-field`, `--bg-stage`)
- Titlebar active/inactive gradients (`--titlebar-active-top/bottom`, `--titlebar-inactive-top/bottom`, `--titlebar-highlight`, `--titlebar-hairline`)
- Borders (`--win-border-outer`, `--win-border-inner`, `--border-hairline`, `--border-control`)
- High-contrast typography (`--text-primary`, `--text-secondary`, `--text-muted`, `--text-disabled`, `--text-on-accent` chosen dynamically for WCAG contrast against `accent`)
- Semantic status colors (`--color-success`, `--color-warning`, `--color-danger`)
- Shell Dock & MenuBar defaults

Any explicit entry in `"tokens"` overrides the auto-derived value.

### 3.3 Parameterized Window Chrome (`chrome` & `--win-btn-*` tokens)

| `chrome` Field | Flat Token | Allowed Values | Default |
|---|---|---|---|
| `buttonSide` | `--win-btn-side` | `"left"` \| `"right"` | `"left"` |
| `buttonOrder` | `--win-btn-order` | Array/CSV of `"close"`, `"minimize"`, `"maximize"` (**`"close"` is mandatory**) | `"close,minimize,maximize"` |
| `buttonStyle` | `--win-btn-style` | `"traffic-light"` \| `"caption"` \| `"pill"` | `"traffic-light"` |
| `titleAlign` | `--win-title-align` | `"center"` \| `"left"` | `"center"` |
| `windowRadius` | `--win-radius` | `0..28` pt | `10` |
| `titlebarHeight` | `--title-h` | `22..64` pt | `28` |
| `borderWidth` | `--win-border` | `0..4` pt | `1` |
| `trafficMono` | `--traffic-mono` | `"true"` \| `"false"` | `"false"` |

Caption/pill button colors & metrics:
- `--win-btn-w`, `--win-btn-h` (e.g. `46px` × `32px` in `pt` for Windows 11 caption buttons)
- `--win-btn-fg`, `--win-btn-fg-inactive`
- `--win-btn-hover-bg`, `--win-btn-pressed-bg`
- `--win-btn-close-hover-bg` (e.g. `#C42B1C`), `--win-btn-close-hover-fg` (e.g. `#FFFFFF`)

### 3.4 Shell & Design System Tokens (`shell` & `--shell-*` / `--ui-style`)

| `shell` Field | Flat Token | Allowed Values | Default |
|---|---|---|---|
| `uiStyle` | `--ui-style` | `"macos"` \| `"fluent"` | `"macos"` |
| `dockStyle` | `--shell-dock-style` | `"floating-pill"` \| `"full-taskbar"` | `"floating-pill"` |
| `dockAlign` | `--shell-dock-align` | `"center"` \| `"left"` | `"center"` |
| `dockIndicator` | `--shell-dock-indicator` | `"dot"` \| `"pill-bar"` | `"dot"` |
| `dockRadius` | `--shell-dock-radius` | `0..28` pt | `18` |
| `menuBarStyle` | `--shell-menubar-style` | `"transparent"` \| `"solid"` \| `"none"` | `"transparent"` |
| `taskbarStart` | `--shell-taskbar-start` | `"true"` \| `"false"` | `"false"` |
| `taskbarTray` | `--shell-taskbar-tray` | `"true"` \| `"false"` | `"false"` |
| `wallpaper` | `--shell-desktop-wallpaper` | Preset ID (e.g. `"win11-bloom"`) or `""` | `""` |
| `desktopTitle` | `--shell-desktop-title` | `"auto"` \| `"hidden"` | `"auto"` |

---

## 4. Validation Rules

`ewok.theme.validate` and `ewok.theme.install` enforce:
- **Hard Errors (block installation)**:
  - Payload > 256 KiB or invalid JSON
  - Invalid theme ID (`name`) or collision with a built-in theme ID
  - Unknown or cyclic `extends` parent
  - Missing `"close"` in `chrome.buttonOrder` / `--win-btn-order`
  - Malformed hex color strings
  - Out-of-range `--title-h` (< 22pt or > 64pt) or `--win-radius` (< 0pt or > 28pt)
- **Warnings (non-blocking, returned to UI)**:
  - WCAG 2.1 contrast ratio < 4.5:1 between `--text-primary` and `--bg-window`
  - WCAG 2.1 contrast ratio < 3.0:1 between `--text-on-accent` and `--color-accent`

---

## 5. Host Service API (`ewok.theme.*`)

| Service | Arguments | Return Value |
|---|---|---|
| `ewok.theme.list` | `{}` | `{ ok, themes: ThemeCatalogEntry[] }` |
| `ewok.theme.resolve` | `{ theme?, accent?, glassStyle?, glassRadius?, glassTint? }` | `{ ok, theme, tokens, chrome, shell, meta }` |
| `ewok.theme.validate` | `{ json? \| path?, forInstall? }` | `{ ok, id, errors, warnings }` |
| `ewok.theme.install` | `{ json? \| path? }` | `{ ok, id, path, meta, warnings }` (+ broadcasts `ewok.theme.catalogChanged`) |
| `ewok.theme.uninstall` | `{ id, force? }` | `{ ok, id }` (+ broadcasts `ewok.theme.catalogChanged`; blocks built-ins and active dependents unless `force: true`) |
| `ewok.theme.export` | `{ id }` | `{ ok, id, json }` |
| `ewok.theme.get` | `{}` | Current active compositor theme metadata |
| `ewok.theme.set` | `{ theme, accent?, colorScheme? }` | Applies theme in `deskd` |

Every `ewok.settings.broadcast` automatically enriches `ewok.settings.changed` with `"resolvedTheme"` so all running and newly launched NSH apps stay synchronized with zero duplicated theme tables.
