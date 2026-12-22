# App Manifest v1 & Shell Contract Specification

This document defines the standardized contract between EwokOS applications, `/bin/nsh`, `/drivers/deskd`, and replaceable system shells (`desktop`, `desktop-mobile`, watch/AR/custom shells).

## 1. App Manifest v1 (`nsh.json`)

Every application installed under `/apps/<dir>/nsh.json` declares a single canonical identity and capability manifest:

```json
{
  "manifestVersion": 1,
  "id": "com.ewokos.finder",
  "shortId": "finder",
  "name": "Finder",
  "role": "app",
  "icon": "finder",
  "category": "system",
  "formFactors": ["desktop", "mobile"],
  "orientation": "any",
  "launchMode": "singleTask",
  "window": {
    "title": "Finder",
    "width": 1360,
    "height": 840,
    "minWidth": 360,
    "minHeight": 260
  },
  "capabilities": {
    "windows": true,
    "host": ["ewok.fs.list", "ewok.fs.read", "ewok.sys.launch"]
  }
}
```

### Normative Fields

| Field | Type | Required | Description |
|---|---|---|---|
| `manifestVersion` | `1` | Recommended | Schema version (`1` for v1). |
| `id` | `string` | **Yes** | Canonical reverse-DNS app identifier (e.g. `com.ewokos.finder`). Used as the authoritative `app_id` in `deskd` windows, lifecycle events, and app registry. |
| `shortId` | `string` | Optional | Legacy short alias (e.g. `finder`) matched by shells/CLI for backward compatibility. Defaults to directory name. |
| `name` | `string` | **Yes** | User-visible display name shown in Dock, Home Screen, Recents, and Task Manager. |
| `role` | `"app" \| "shell" \| "widget"` | Optional | Defaults to `"app"`. Shells declare `"shell"` (protected system UI, never listed as launchable user apps); desktop widgets declare `"widget"`. |
| `icon` | `string` | Optional | Named icon token resolved via `apps/shared/icons.ts` or relative asset path. Defaults to `shortId`. |
| `category` | `"system" \| "media" \| "utilities" \| "graphics" \| "productivity" \| "other"` | Optional | Grouping hint for launchers and app drawers. |
| `formFactors` | `("desktop" \| "mobile" \| "tablet" \| "ar")[]` | Optional | Supported form factors. Defaults to `["desktop", "mobile"]`. Shells filter or adapt presentation accordingly. |
| `orientation` | `"any" \| "portrait" \| "landscape"` | Optional | Preferred screen orientation on mobile devices. Defaults to `"any"`. |
| `launchMode` | `"singleTask" \| "singleInstance" \| "multiWindow"` | Optional | Defaults to `"singleTask"` (re-launching activates existing window instead of spawning duplicates). |
| `capabilities` | `object` | **Yes** | Declared NSH/host capabilities enforced at runtime. |

## 2. App Registry (`ewok.apps.list`)

Shells MUST NOT hardcode application lists or binary paths:

- `/bin/nsh` provides the `ewok.apps.list` host service, which scans `/apps/*/nsh.json` (plus optional native system apps declared in `/etc/desk/apps.json` or `/etc/desk/shell.json`) and returns normalized v1 app descriptors (`id`, `shortId`, `name`, `role`, `icon`, `category`, `formFactors`, `orientation`, `launchMode`, `path`, `entry`, `native`).
- Shells launch apps via `ewok.sys.launch` using the descriptor's `path`/`args` (or by canonical `appId`).

## 3. Session & Shell Selection Contract (`/etc/desk/session.json`)

The active shell is configured declaratively in `/etc/desk/session.json` rather than hardcoded in `/etc/init0.rd`, `app_host.rs`, or `taskmgr`:

```json
{
  "version": 1,
  "shell": "/apps/desktop",
  "mode": "desktop",
  "formFactor": "desktop",
  "isolateShell": true
}
```

- Supported modes: `"desktop"` (`/apps/desktop`), `"mobile"` (`/apps/desktop-mobile`), or any custom `/apps/<name>` whose `nsh.json` declares `"role": "shell"`. (`formFactor` is retained as a legacy alias synchronized with `mode`.)
- Runtime live switching persists overrides to `/tmp/desk-session.json` (checked before `/etc/desk/session.json`) and validates `"role": "shell"` via `ewok.session.switchShell`.
- `/bin/nsh --session` (or `--shell`) reads `/etc/desk/session.json` to locate and start the configured shell with `DESK_CONN_FLAG_SHELL | DESK_CONN_FLAG_CAPTURE | DESK_CONN_FLAG_INPUT_INJECT`.
- Ordinary apps run in a separate unprivileged app daemon (`/bin/nsh --app-daemon`) or `--standalone` process connecting to `/dev/desk` with **zero** privileged flags, guaranteeing:
  1. A slow or stalled app never blocks the shell (MenuBar, Dock, Home Screen, Gesture Bar, Recents).
  2. `deskd` enforces privilege isolation at the `/dev/desk` connection boundary.
  3. Task Manager protects apps by `"role": "shell"` metadata rather than hardcoded `"desktop"` / `"shell"` string checks.

## 4. Shared Shell SDK (`apps/shared/shell.ts` & `apps/shared/icons.ts`)

Common shell state and typed RPC wrappers live in `apps/shared/` so `desktop`, `desktop-mobile`, and future shells share one implementation:

- `display`, `windows`, `apps`, `prefs`, `insets`, `tokens` reactive signals
- `wm` window controls (`activate`, `minimize`, `maximize`, `restore`, `close`, `setGeometry`, `setPolicy`)
- `launchApp(app)` respecting `launchMode` (`singleTask` activation vs launch)
- `setTheme(...)` / `setInsets(...)` / `grabGesture(...)` wired to Desk Protocol v1.3
- Shared vector icon registry (`apps/shared/icons.ts`)

## 5. App Lifecycle & Resource Contract

Apps receive lifecycle state via NSH `Environment.lifecycle` (`"active" | "inactive" | "background"`) driven by `DESK_EVT_WIN_LIFECYCLE`:

| State | Visible | Input | Rendering & Buffers |
|---|---|---|---|
| `active` | Yes | Focused | Full refresh rate (paced to display refresh). |
| `inactive` | Yes | Unfocused | Renders on state change; animations may continue. |
| `background` | No (minimized / occluded) | None | NSH pauses `DeskSurfaceSlot::flush()`; Subsurface workers pause (`pause`). |
| `suspended` | No | None | Apps should release transient caches; compositor does not schedule frames. |

Apps MUST design all host communication assuming the shell and each app may live in separate OS processes (never rely on shared in-process JS globals across apps).
