// Shared EwokOS Shell SDK (Desk Protocol v1.3 + App Manifest v1).
//
// Used by peer shells (`/apps/desktop` and `/apps/desktop-mobile`) so both
// share one typed contract for window management, WM policies, safe-area
// insets, phased gestures, app registry discovery, and live theme sync.

import { host, signal } from "nsh";
import {
  DEFAULT_THEME_PREFS,
  fetchResolvedTheme,
  getResolvedTheme,
  GLASS_TINTS,
  type GlassStyle,
  type GlassTintId,
  type ResolvedTheme,
  resolveTokens,
  type ThemeTokens,
} from "./theme";

export interface Rect {
  x: number;
  y: number;
  width: number;
  height: number;
}

export interface Display {
  width: number;
  height: number;
  physicalWidth?: number;
  physicalHeight?: number;
  scale?: number;
  rotation?: number;
  shape: string;
  radius: number;
  safe: Rect;
}

export type WinState = "normal" | "minimized" | "maximized" | "fullscreen";

export interface WinInfo {
  id: number;
  title: string;
  app: string;
  state: WinState;
  focused: boolean;
  mapped: boolean;
  hibernated?: boolean;
}

export interface AppEntry {
  id: string;
  shortId: string;
  name: string;
  role: "app" | "shell";
  path: string;
  icon: string;
  category: string;
  formFactors: string[];
  orientation: string;
  launchMode: string;
  dockOrder: number;
  pinned: boolean;
  accent: string;
  native: boolean;
  iconFile?: string;
  xapp?: boolean;
}

export interface GestureEvent {
  kind:
    | "tap"
    | "double_tap"
    | "long_press"
    | "swipe"
    | "pinch"
    | "rotate"
    | "edge_left"
    | "edge_right"
    | "edge_top"
    | "edge_bottom"
    | "unknown";
  phase: "discrete" | "begin" | "update" | "end" | "cancel";
  grabId: number;
  winId: number;
  x: number;
  y: number;
  dx: number;
  dy: number;
  fingers: number;
}

export interface InsetsInfo {
  top: number;
  right: number;
  bottom: number;
  left: number;
  keyboardHeight: number;
  keyboardAnimMs: number;
}

export interface ShellPrefs {
  theme: string;
  accent: string;
  glassStyle: GlassStyle;
  glassRadius: number;
  glassTint: GlassTintId;
  wallpaperPreset: string;
  wallpaperFit: "cover" | "contain" | "fill";
  showDesktopTitle: boolean;
  desktopTitle: string;
  desktopSubtitle: string;
  menuBarStyle: "auto" | "dark" | "light";
  dockStyle: "auto" | "dark" | "light";
  dockMode: "show" | "auto-hide" | "hidden";
  wifiEnabled?: boolean;
  wifiNetwork?: string;
  bluetoothEnabled?: boolean;
}

export const DEFAULT_SHELL_PREFS: ShellPrefs = {
  theme: DEFAULT_THEME_PREFS.theme,
  accent: DEFAULT_THEME_PREFS.accent,
  glassStyle: DEFAULT_THEME_PREFS.glassStyle,
  glassRadius: DEFAULT_THEME_PREFS.glassRadius,
  glassTint: DEFAULT_THEME_PREFS.glassTint,
  wallpaperPreset: "starwars",
  wallpaperFit: "cover",
  showDesktopTitle: true,
  desktopTitle: "EwokOS",
  desktopSubtitle: "A long time ago in a galaxy far, far away…",
  menuBarStyle: "auto",
  dockStyle: "auto",
  dockMode: "show",
  wifiEnabled: true,
  wifiNetwork: "EwokNet-5G",
  bluetoothEnabled: true,
};

export const shellDisplay = signal<Display | null>(null);
export const shellWindows = signal<WinInfo[]>([]);
export const shellApps = signal<AppEntry[]>([]);
export const shellPrefs = signal<ShellPrefs>(DEFAULT_SHELL_PREFS);
export const shellInsets = signal<InsetsInfo>({
  top: 0,
  right: 0,
  bottom: 0,
  left: 0,
  keyboardHeight: 0,
  keyboardAnimMs: 0,
});

let cachedPrefsRef: ShellPrefs | null = null;
let cachedResolvedRef: ResolvedTheme | null = null;
let cachedTokens: ThemeTokens | null = null;

export const shellTokens = (): ThemeTokens => {
  const p = shellPrefs();
  const resolved = getResolvedTheme();
  if (p !== cachedPrefsRef || resolved !== cachedResolvedRef || cachedTokens === null) {
    cachedPrefsRef = p;
    cachedResolvedRef = resolved;
    cachedTokens = resolveTokens(p, resolved);
  }
  return cachedTokens;
};

function call<T>(name: string, data: unknown = {}): Promise<T> {
  return host.call(`ewok.${name}`, data) as Promise<T>;
}

export function mergeShellPrefs(raw: Partial<ShellPrefs> | null | undefined): ShellPrefs {
  const cur = shellPrefs();
  if (!raw || typeof raw !== "object") return cur;
  const next: ShellPrefs = {
    theme: typeof raw.theme === "string" && raw.theme ? raw.theme : cur.theme,
    accent: typeof raw.accent === "string" && raw.accent ? raw.accent : cur.accent,
    glassStyle:
      raw.glassStyle === "blur" ? "blur" : raw.glassStyle === "acrylic" ? "acrylic" : cur.glassStyle,
    glassRadius:
      typeof raw.glassRadius === "number" && raw.glassRadius >= 4 ? raw.glassRadius : cur.glassRadius,
    glassTint:
      raw.glassTint && GLASS_TINTS.some((g) => g.id === raw.glassTint)
        ? raw.glassTint
        : cur.glassTint,
    wallpaperPreset:
      typeof raw.wallpaperPreset === "string" && raw.wallpaperPreset
        ? raw.wallpaperPreset
        : cur.wallpaperPreset,
    wallpaperFit:
      raw.wallpaperFit === "contain" || raw.wallpaperFit === "fill" || raw.wallpaperFit === "cover"
        ? raw.wallpaperFit
        : cur.wallpaperFit,
    showDesktopTitle:
      typeof raw.showDesktopTitle === "boolean" ? raw.showDesktopTitle : cur.showDesktopTitle,
    desktopTitle: typeof raw.desktopTitle === "string" ? raw.desktopTitle : cur.desktopTitle,
    desktopSubtitle:
      typeof raw.desktopSubtitle === "string" ? raw.desktopSubtitle : cur.desktopSubtitle,
    menuBarStyle:
      raw.menuBarStyle === "dark" || raw.menuBarStyle === "light" || raw.menuBarStyle === "auto"
        ? raw.menuBarStyle
        : cur.menuBarStyle,
    dockStyle:
      raw.dockStyle === "dark" || raw.dockStyle === "light" || raw.dockStyle === "auto"
        ? raw.dockStyle
        : cur.dockStyle,
    dockMode:
      raw.dockMode === "show" || raw.dockMode === "auto-hide" || raw.dockMode === "hidden"
        ? raw.dockMode
        : cur.dockMode,
    wifiEnabled: typeof raw.wifiEnabled === "boolean" ? raw.wifiEnabled : cur.wifiEnabled,
    wifiNetwork: typeof raw.wifiNetwork === "string" && raw.wifiNetwork ? raw.wifiNetwork : cur.wifiNetwork,
    bluetoothEnabled:
      typeof raw.bluetoothEnabled === "boolean" ? raw.bluetoothEnabled : cur.bluetoothEnabled,
  };
  shellPrefs.set(next);
  if (next.theme !== cur.theme || !getResolvedTheme()) {
    void fetchResolvedTheme(next.theme);
  }
  return next;
}

export function findAppForWindow(w: WinInfo, apps: AppEntry[] = shellApps()): AppEntry | undefined {
  const appLow = (w.app || "").toLowerCase();
  const titleLow = (w.title || "").toLowerCase();
  return apps.find(
    (a) =>
      a.id.toLowerCase() === appLow ||
      a.shortId.toLowerCase() === appLow ||
      a.icon.toLowerCase() === appLow ||
      a.name.toLowerCase() === titleLow ||
      a.shortId.toLowerCase() === titleLow,
  );
}

export function displayWindowTitle(w: WinInfo, reg?: AppEntry): string {
  const entry = reg ?? findAppForWindow(w);
  if (entry?.xapp) return entry.name;
  return w.title || entry?.name || w.app;
}

export function refreshShellWindows(): Promise<WinInfo[]> {
  return call<{ windows: WinInfo[] }>("wm.subscribe").then(
    (r) => {
      shellWindows.set(r.windows);
      return r.windows;
    },
    () => shellWindows(),
  );
}

/** Queries the live compositor desktop frame rate (real frames presented in the last 1s). */
export function queryDesktopFps(): Promise<number> {
  return call<{ fps?: number }>("gpu.info").then(
    (r) => (typeof r?.fps === "number" && Number.isFinite(r.fps) ? Math.max(0, Math.round(r.fps)) : 0),
    () => 0,
  );
}

export function refreshShellApps(formFactor?: "desktop" | "tablet" | "mobile"): Promise<AppEntry[]> {
  return call<{ ok: boolean; apps: AppEntry[] }>("apps.list", {
    role: "app",
    ...(formFactor ? { formFactor } : {}),
  }).then(
    (r) => {
      const list = Array.isArray(r.apps) ? r.apps : [];
      shellApps.set(list);
      return list;
    },
    () => shellApps(),
  );
}

export function connectShell(opts?: {
  formFactor?: "desktop" | "tablet" | "mobile" | ((d: Display) => "desktop" | "tablet" | "mobile" | undefined);
  onGesture?: (g: GestureEvent) => void;
}): void {
  let bootstrapped = false;
  host.on("ewok.connected", (data) => {
    const disp = (data as { display?: Display } | null)?.display;
    if (disp && disp.width > 0 && disp.height > 0) {
      shellDisplay.set(disp);
    }
    if (!bootstrapped) {
      bootstrapped = true;
      void fetchResolvedTheme(shellPrefs().theme);
      void refreshShellWindows();
      const ff =
        typeof opts?.formFactor === "function"
          ? disp
            ? opts.formFactor(disp)
            : undefined
          : opts?.formFactor;
      void refreshShellApps(ff);
    }
  });
  host.on("ewok.wm.windows", (data) => {
    shellWindows.set((data as { windows: WinInfo[] }).windows);
  });
  host.on("ewok.settings.changed", (data) => {
    mergeShellPrefs(data as Partial<ShellPrefs>);
  });
  host.on("ewok.theme.changed", (data) => {
    const raw = (data ?? {}) as { theme?: string };
    if (typeof raw.theme === "string" && raw.theme) {
      mergeShellPrefs({ theme: raw.theme });
    } else {
      void fetchResolvedTheme(shellPrefs().theme);
    }
  });
  host.on("ewok.insets.changed", (data) => {
    shellInsets.set(data as InsetsInfo);
  });
  if (opts?.onGesture) {
    host.on("ewok.gesture", (data) => {
      opts.onGesture?.(data as GestureEvent);
    });
  }
}

export const shellWm = {
  activate: (id: number) => call<null>("wm.activate", { id }).catch(() => {}),
  minimize: (id: number) => call<null>("wm.minimize", { id }).catch(() => {}),
  maximize: (id: number) => call<null>("wm.maximize", { id }).catch(() => {}),
  restore: (id: number) => call<null>("wm.restore", { id }).catch(() => {}),
  close: (id: number) => call<null>("wm.close", { id }).catch(() => {}),
  setGeometry: (id: number, rect: Rect) =>
    call<{ ok: boolean }>("wm.setGeometry", {
      id,
      x: rect.x,
      y: rect.y,
      width: rect.width,
      height: rect.height,
    }).catch(() => ({ ok: false })),
  setPolicy: (opts: {
    mode: "desktop" | "mobile" | "kiosk";
    stripDecorations?: boolean;
    noImplicitMenubar?: boolean;
    autoMaximize?: boolean;
    minTarget?: { x: number; y: number; w: number; h: number };
  }) => call<{ ok: boolean }>("wm.setPolicy", opts).catch(() => ({ ok: false })),
};

export const shellDisplayApi = {
  info: () => call<Display>("display.info"),
  setMode: (width: number, height: number) =>
    call<{ ok: boolean; display?: Display }>("display.setMode", { width, height }),
  setConfig: (opts: { rotation?: 0 | 90 | 180 | 270; scale?: number }) =>
    call<{ ok: boolean }>("display.setConfig", opts),
  setInsets: (opts: {
    top?: number;
    bottom?: number;
    left?: number;
    right?: number;
    keyboardHeight?: number;
    keyboardAnimMs?: number;
  }) => call<{ ok: boolean }>("display.setInsets", opts).catch(() => ({ ok: false })),
  setPower: (state: "on" | "dim" | "off") =>
    call<{ ok: boolean }>("display.setPower", { state }).catch(() => ({ ok: false })),
};

export const shellGesture = {
  grab: (kind: string, fingers = 1) =>
    call<{ ok: boolean; grabId?: number }>("gesture.grab", { kind, fingers }).catch(() => ({
      ok: false,
    })),
  ungrab: (grabId: number) =>
    call<{ ok: boolean }>("gesture.ungrab", { grabId }).catch(() => ({ ok: false })),
};

export const shellTheme = {
  get: () =>
    call<{
      ok: boolean;
      generation?: number;
      colorScheme?: "light" | "dark";
      accentArgb?: number;
      theme?: string;
    }>("theme.get").catch(() => ({ ok: false })),
  set: (opts: { theme?: string; colorScheme?: "light" | "dark"; accent?: string }) =>
    call<{ ok: boolean }>("theme.set", opts).catch(() => ({ ok: false })),
  broadcast: (patch: Record<string, unknown>) =>
    call<{ ok: boolean }>("settings.broadcast", patch).catch(() => ({ ok: false })),
};

export function shellLaunch(path: string, args: string[] = []): Promise<{ pid: number }> {
  return call<{ pid: number }>("sys.launch", { path, args });
}

/**
 * Standard Spec §4 launcher honoring `launchMode`:
 * - `"multiWindow"` always spawns a new instance.
 * - `"singleTask"` / `"singleInstance"` activates an existing matching window
 *   when present, otherwise launches `app.path`.
 */
export function launchApp(app: AppEntry): Promise<void> {
  if (app.launchMode !== "multiWindow") {
    const existing = shellWindows().find(
      (w) =>
        w.app.toLowerCase() === app.shortId.toLowerCase() ||
        w.app.toLowerCase() === app.id.toLowerCase(),
    );
    if (existing) {
      if (existing.state === "minimized") {
        return shellWm.restore(existing.id).then(() => shellWm.activate(existing.id));
      }
      return shellWm.activate(existing.id).then(() => {});
    }
  }
  return shellLaunch(app.path).then(
    () => {},
    () => {},
  );
}

export function shellSetBackground(
  window: string,
  image: string | null,
  fit: "cover" | "contain" | "fill" = "cover",
) {
  return call<null>("window.background", { window, image, fit }).catch(() => {});
}

export function shellSetBackdrop(
  window: string,
  opts: {
    style: "acrylic" | "blur" | "none";
    radius: number;
    tint: string | number;
    cornerRadius: number;
  },
) {
  return call<{ ok?: boolean }>("window.setBackdrop", {
    window,
    style: opts.style,
    radius: opts.radius,
    tint: opts.tint,
    cornerRadius: opts.cornerRadius,
  }).catch(() => {});
}

export function shellReadText(path: string): Promise<{ ok: boolean; text?: string }> {
  return call<{ ok: boolean; text?: string }>("fs.read", { path }).catch(() => ({ ok: false }));
}
