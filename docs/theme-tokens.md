# Theme Tokens v1.0

Source of truth for the EwokOS Desktop CSS-like theme token system. Adding a new theme only requires placing a JSON file in `deploy/themes/<name>.json` (deployed to `/etc/desk/themes/<name>.json`) — no C changes needed.

## Files & Live Reload

- `/etc/desk/theme.json` — active theme selector persisted across boots: `{ "theme": "macos-dark" }` (missing/invalid falls back to built-in defaults).
- `/etc/desk/themes/<name>.json` — one theme per file: `{"name", "extends"?, "tokens": { "--token": "value" }}`.
- `extends` — single inheritance (parent applied first, child overrides); cycles stop safely.
- **Shipped themes**: `macos-dark` (default), `macos-light`, `apple-light`, `midnight-ocean`, `emerald-noir`.
- **Live hot-reload**: System Settings (`/apps/settings`) writes the active theme to `/etc/desk/theme.json` and `/tmp/desk-theme.txt`, then broadcasts `ewok.settings.changed` via `ewok.settings.broadcast`; `deskd` reloads window chrome tokens immediately via `dui_theme_load()` + `damage_all()`, and all running NSH apps update their palettes in real time.

## Value syntax & rules

- **color**: `#RGB`, `#RRGGBB`, `#RRGGBBAA` (alpha last, CSS order) → runtime `0xAARRGGBB` (`dui_theme_color`); `#RRGGBB` = opaque (`FF`).
  Semi-transparent black is written `#00000040` (not `#40000000`, which parses as RGB `#400000` with alpha `00`).
- **Token table sync**: compiled-in defaults live in `libs/libdui/src/dui_theme.c` and are shared across `deskd` and system themes under `deploy/themes/`.
- **px**: integer with or without `px` suffix (`"10px"` or `"10"`); clamped `>= 0`. Font tokens are clamped `>= DUI_FONT_MIN_PX` (15).
- **enum/string**: plain string (e.g. font role name).
- Values must be quoted strings; unquoted numbers/enums are ignored (debug log once). Unknown tokens and invalid values are ignored (debug log once) and the token falls back to the compiled-in default.
- Defaults live in `libs/libdui/src/dui_theme.c` (`k_defaults[]`, macos-light) and are mirrored as fallback constants in `libs/protocol/include/desk/theme.h` next to the `T_TOK_*` name macros.
- C API (`<dui/theme.h>`): `dui_theme_load`, `dui_theme_load_default`, `dui_theme_color`, `dui_theme_px`, `dui_theme_str`, `dui_theme_has`, `dui_theme_name`. Host/test override for the config dir: env `DUI_THEME_DIR` (default `/etc/desk`).
- Startup & hot-reload logs: `deskd` prints `theme: loaded <name>` / `theme: defaults`.

## Token table

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|

### Global

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|
| `--color-accent` | color | `#6EA8FF` | both | accent blue used for rings/selection |
| `--color-text` | color | `#FFFFFF` | both | primary text on chrome |
| `--color-text-secondary` | color | `#C9CDD8` | both | secondary text (menu titles) |
| `--color-text-muted` | color | `#9AA0AC` | both | muted/disabled text |
| `--text-caption-px` | px | `15px` | both | caption font size (>=15) |
| `--text-small-px` | px | `17px` | both | small (menubar app name) font size (>=15) |
| `--text-body-px` | px | `20px` | both | body font size (>=15) |
| `--text-title-px` | px | `24px` | both | window title / hero font size (>=15) |
| `--font-ui` | enum/string | `ui` | both | UI font family role name (enum) |
| `--color-title-active` | color | `#F5F6F8` | deskd | focused window title text |
| `--color-title-inactive` | color | `#9AA0AC` | deskd | unfocused window title text |

### Window chrome (deskd)

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|
| `--win-radius` | px | `10px` | deskd | window outer corner radius |
| `--win-border` | px | `1px` | deskd | window border width |
| `--title-h` | px | `38px` | deskd | titlebar height |
| `--titlebar-active-top` | color | `#3A3D45F0` | deskd | focused titlebar gradient top stop |
| `--titlebar-active-bottom` | color | `#2C2F36F0` | deskd | focused titlebar gradient bottom stop (window body base) |
| `--titlebar-inactive-top` | color | `#2B2E35E0` | deskd | unfocused titlebar gradient top stop |
| `--titlebar-inactive-bottom` | color | `#24272DE0` | deskd | unfocused titlebar gradient bottom stop |
| `--titlebar-highlight` | color | `#FFFFFF1F` | deskd | 1px top inner highlight on titlebar |
| `--titlebar-hairline` | color | `#00000059` | deskd | 1px bottom hairline of titlebar |
| `--win-border-outer` | color | `#00000066` | deskd | 1px outer border color |
| `--win-border-inner` | color | `#FFFFFF14` | deskd | 1px inner highlight border color |
| `--win-shadow-color` | color | `#000000` | deskd | base RGB of window drop shadow |
| `--win-shadow-blur` | px | `32px` | deskd | drop shadow blur radius |
| `--win-shadow-dy` | px | `8px` | deskd | drop shadow vertical offset |
| `--win-shadow-alpha-active` | px | `30` | deskd | focused shadow alpha 0-255 (default 30) |
| `--win-shadow-alpha-inactive` | px | `16` | deskd | unfocused shadow alpha 0-255 (default 16) |
| `--traffic-close` | color | `#FF5F57` | deskd | close button fill |
| `--traffic-close-ring` | color | `#E0443E` | deskd | close button 1px ring |
| `--traffic-minimize` | color | `#FEBC2E` | deskd | minimize button fill |
| `--traffic-minimize-ring` | color | `#DEA123` | deskd | minimize button 1px ring |
| `--traffic-maximize` | color | `#28C840` | deskd | maximize button fill |
| `--traffic-maximize-ring` | color | `#1DAD2B` | deskd | maximize button 1px ring |
| `--traffic-inactive` | color | `#4A4D55` | deskd | all lights fill when window unfocused |
| `--traffic-inactive-ring` | color | `#5D6068` | deskd | all lights ring when window unfocused |
| `--traffic-disabled` | color | `#3A3D45` | deskd | light fill when control disabled by flags |
| `--traffic-disabled-ring` | color | `#4A4D55` | deskd | light ring when control disabled |
| `--traffic-glyph` | color | `#0000004D` | deskd | hover glyph color (black, ~30% alpha) |
| `--traffic-highlight` | color | `#FFFFFF22` | deskd | subtle top highlight on each light |
| `--traffic-d` | px | `12px` | deskd | light diameter |
| `--traffic-pitch` | px | `20px` | deskd | horizontal distance between light centres |
| `--traffic-pad` | px | `14px` | deskd | left inset of first light centre from window outer left |
| `--traffic-hit` | px | `20px` | deskd | hit box side (centred on each light) |
| `--traffic-hover-pct` | px | `12` | deskd | hover brighten percent |
| `--traffic-glyph-alpha-disabled` | px | `48` | deskd | glyph alpha byte when control disabled |

### Menu bar (deskshell)

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|
| `--shell-menubar-height` | px | `32px` | deskshell | menubar height (reserved top strut for maximized windows) |
| `--shell-menubar-bg-top` | color | `#1C1F26E6` | deskshell | menubar glass gradient top |
| `--shell-menubar-bg-bottom` | color | `#161920E6` | deskshell | menubar glass gradient bottom |
| `--shell-menubar-border` | color | `#FFFFFF1F` | deskshell | menubar 1px bottom hairline |
| `--shell-menubar-shadow` | color | `#0000002E` | deskshell | menubar soft shadow color (black, alpha ~0.18) |
| `--shell-menubar-shadow-blur` | px | `6px` | deskshell | menubar shadow blur |
| `--shell-menubar-pad-left` | px | `14px` | deskshell | menubar left padding to logo |
| `--shell-menubar-logo-size` | px | `18px` | deskshell | menubar logo glyph size |
| `--shell-menubar-app-fg` | color | `#FFFFFF` | deskshell | active app name text color |
| `--shell-menubar-menu-fg` | color | `#C9CDD8` | deskshell | menu title text color |
| `--shell-menubar-menu-hover` | color | `#FFFFFF1A` | deskshell | menu hover pill fill |
| `--shell-menubar-menu-active` | color | `#FFFFFF26` | deskshell | menu active pill fill |
| `--shell-menubar-pill-radius` | px | `6px` | deskshell | menu pill corner radius |
| `--shell-menubar-menu-gap` | px | `14px` | deskshell | gap between menu titles |
| `--shell-menubar-icon-size` | px | `18px` | deskshell | status icon size |
| `--shell-menubar-icon-color` | color | `#FFFFFFE6` | deskshell | status icon color |
| `--shell-menubar-icon-gap` | px | `10px` | deskshell | gap between status icons |
| `--shell-menubar-pad-right` | px | `16px` | deskshell | menubar right padding |

### Dock (deskshell)

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|
| `--shell-dock-height` | px | `72px` | deskshell | dock pill height |
| `--shell-dock-bg-top` | color | `#232730D9` | deskshell | dock glass gradient top |
| `--shell-dock-bg-bottom` | color | `#191C22D9` | deskshell | dock glass gradient bottom |
| `--shell-dock-radius` | px | `18px` | deskshell | dock corner radius |
| `--shell-dock-border` | color | `#FFFFFF2B` | deskshell | dock 1px border |
| `--shell-dock-shadow` | color | `#00000038` | deskshell | dock soft shadow color (black, alpha ~0.22) |
| `--shell-dock-shadow-blur` | px | `24px` | deskshell | dock shadow blur |
| `--shell-dock-shadow-dy` | px | `6px` | deskshell | dock shadow vertical offset |
| `--shell-dock-margin-bottom` | px | `10px` | deskshell | dock bottom margin |
| `--shell-dock-pad-x` | px | `12px` | deskshell | dock side padding |
| `--shell-dock-icon-size` | px | `48px` | deskshell | dock icon size |
| `--shell-dock-icon-gap` | px | `16px` | deskshell | gap between dock icons |
| `--shell-dock-icon-min-size` | px | `36px` | deskshell | minimum icon size when overflowing |
| `--shell-dock-icon-radius` | px | `12px` | deskshell | icon tile corner radius |
| `--shell-dock-icon-highlight` | color | `#FFFFFF33` | deskshell | icon tile 1px inner highlight |
| `--shell-dock-icon-edge` | color | `#00000033` | deskshell | icon tile lower edge shade (black, alpha 0.20) |
| `--shell-dock-max-width` | px | `880px` | deskshell | dock max width |
| `--shell-dock-screen-margin` | px | `80px` | deskshell | horizontal screen margin kept free around dock |
| `--shell-dock-separator` | color | `#FFFFFF26` | deskshell | pinned/running separator color |
| `--shell-dock-separator-w` | px | `1px` | deskshell | separator width |
| `--shell-dock-separator-h` | px | `40px` | deskshell | separator height |
| `--shell-dock-dot` | color | `#FFFFFFB3` | deskshell | running indicator dot color |
| `--shell-dock-dot-active` | color | `#FFFFFFF2` | deskshell | focused app indicator dot color |
| `--shell-dock-dot-size` | px | `4px` | deskshell | indicator dot diameter |
| `--shell-dock-dot-offset` | px | `6px` | deskshell | dot distance below icon |
| `--shell-dock-ring` | color | `#6EA8FF` | deskshell | focused app icon accent ring color |
| `--shell-dock-hover-scale` | px | `118` | deskshell | hover icon scale percent (100-150) |
| `--shell-dock-tooltip-bg` | color | `#11141AE6` | deskshell | tooltip pill background |
| `--shell-dock-tooltip-border` | color | `#FFFFFF26` | deskshell | tooltip 1px border |
| `--shell-dock-tooltip-radius` | px | `8px` | deskshell | tooltip corner radius |
| `--shell-dock-tooltip-fg` | color | `#FFFFFF` | deskshell | tooltip text color |
| `--shell-dock-tooltip-font` | px | `15px` | deskshell | tooltip font px (>=15) |
| `--shell-dock-tooltip-pad-x` | px | `10px` | deskshell | tooltip horizontal padding |
| `--shell-dock-tooltip-pad-y` | px | `5px` | deskshell | tooltip vertical padding |
| `--shell-dock-tooltip-gap` | px | `8px` | deskshell | gap between icon and tooltip |

### Dock icon tiles

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|
| `--shell-icon-files-top` | color | `#5AC8FA` | deskshell | Files icon gradient top |
| `--shell-icon-files-bottom` | color | `#2F7CF6` | deskshell | Files icon gradient bottom |
| `--shell-icon-terminal-top` | color | `#3A3F4A` | deskshell | Terminal icon gradient top |
| `--shell-icon-terminal-bottom` | color | `#20242C` | deskshell | Terminal icon gradient bottom |
| `--shell-icon-demo-top` | color | `#7C6CFF` | deskshell | Demo icon gradient top |
| `--shell-icon-demo-bottom` | color | `#4B3FD6` | deskshell | Demo icon gradient bottom |
| `--shell-icon-pixel-top` | color | `#B06CFF` | deskshell | Pixel Pad icon gradient top |
| `--shell-icon-pixel-bottom` | color | `#6A3FD6` | deskshell | Pixel Pad icon gradient bottom |
| `--shell-icon-settings-top` | color | `#7A8699` | deskshell | Settings icon gradient top |
| `--shell-icon-settings-bottom` | color | `#4C5666` | deskshell | Settings icon gradient bottom |
| `--shell-icon-trash-top` | color | `#9AA3B2` | deskshell | Trash icon gradient top |
| `--shell-icon-trash-bottom` | color | `#6B7382` | deskshell | Trash icon gradient bottom |
| `--shell-icon-unknown-top` | color | `#8E99AD` | deskshell | Unknown app icon gradient top |
| `--shell-icon-unknown-bottom` | color | `#5B6474` | deskshell | Unknown app icon gradient bottom |
| `--shell-icon-glyph` | color | `#FFFFFF` | deskshell | icon glyph color |

### Wallpaper

| Token | Type | Default | Owner | Meaning |
|---|---|---|---|---|
| `--shell-wallpaper-top` | color | `#0A1428` | deskshell | wallpaper gradient top |
| `--shell-wallpaper-bottom` | color | `#1B2B4D` | deskshell | wallpaper gradient bottom |
| `--shell-wallpaper-glow` | color | `#2E55A8` | deskshell | wallpaper glow blob color |
| `--shell-wallpaper-hero` | color | `#EEF2FF` | deskshell | wallpaper headline color |
| `--shell-wallpaper-sub` | color | `#7F93C4` | deskshell | wallpaper subtitle color |
