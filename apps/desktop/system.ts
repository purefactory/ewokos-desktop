// The EwokOS system services as the shell uses them: one typed function per
// `ewok.*` host call (platform/src/services.rs has the table) and two
// signals the host keeps current, the display and the window list.
//
// Every call needs `"host": ["ewok.*"]` (or the names) in nsh.json.

import { host, signal } from "nsh";
import type { AppEntry } from "./shared/shell";
import {
  DEFAULT_THEME_PREFS,
  fetchResolvedTheme,
  getResolvedTheme,
  GLASS_TINTS,
  type GlassStyle,
  type GlassTintId,
  registerResolvedTheme,
  resolveTokens,
  type ThemeTokens,
} from "./shared/theme";

export type { AppEntry };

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
  /** `rect`, `round` or `rounded_rect`. */
  shape: string;
  radius: number;
  /** The part of the panel nothing covers (a cutout, a round edge). */
  safe: Rect;
}

export type WinState = "normal" | "minimized" | "maximized" | "fullscreen";

/** A taskbar window of any app, as deskd lists them (bottom-most first). */
export interface WinInfo {
  id: number;
  title: string;
  /** Its app id (`finder`, `taskmgr`, `Calculator`, …). */
  app: string;
  state: WinState;
  focused: boolean;
  mapped: boolean;
}

export interface FileText {
  ok: boolean;
  path: string;
  text?: string;
  truncated?: boolean;
  error?: string;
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
}

export const DEFAULT_PREFS: ShellPrefs = {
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
};

/** The display geometry published by `/bin/nsh`. */
export const display = signal<Display | null>(null);
/** Every app's taskbar windows. */
export const windows = signal<WinInfo[]>([]);
/** Discovered desktop applications (EwokOS NSH apps + native EwokOS X apps). */
export const desktopApps = signal<AppEntry[]>([]);
/** Live system appearance & desktop preferences. */
export const prefs = signal<ShellPrefs>(DEFAULT_PREFS);
/** Live unified CSS theme tokens derived from `prefs()`. */
export const tokens = (): ThemeTokens => resolveTokens(prefs());

export function mergePrefs(raw: Partial<ShellPrefs> | null | undefined): ShellPrefs {
  const cur = prefs();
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
    desktopTitle:
      typeof raw.desktopTitle === "string" ? raw.desktopTitle : cur.desktopTitle,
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
  };
  prefs.set(next);
  return next;
}

function call<T>(name: string, data: unknown = {}): Promise<T> {
  return host.call(`ewok.${name}`, data) as Promise<T>;
}

function warn(what: string) {
  return (error: Error) => console.warn(`shell: ${what}: ${error.message}`);
}

export function refreshWindows(): Promise<WinInfo[]> {
  return call<{ windows: WinInfo[] }>("wm.subscribe").then(
    (r) => {
      windows.set(r.windows);
      return r.windows;
    },
    (error: Error) => {
      warn("wm.subscribe")(error);
      return windows();
    },
  );
}

export function refreshApps(): Promise<AppEntry[]> {
  return call<{ apps: AppEntry[] }>("apps.list", { role: "app", formFactor: "desktop" }).then(
    (r) => {
      const list = Array.isArray(r?.apps) ? r.apps : [];
      desktopApps.set(list);
      return list;
    },
    () => desktopApps(),
  );
}

/** Subscribes to display geometry (`ewok.connected`) and live window list updates. */
export function connect(): void {
  host.on("ewok.connected", (data) => {
    display.set((data as { display: Display }).display);
    refreshWindows();
    refreshApps();
  });
  host.on("ewok.wm.windows", (data) => windows.set((data as { windows: WinInfo[] }).windows));
  host.on("ewok.settings.changed", (data) => {
    const raw = data as (Partial<ShellPrefs> & { resolvedTheme?: unknown }) | null;
    if (raw?.resolvedTheme) {
      registerResolvedTheme(raw.resolvedTheme);
    }
    const next = mergePrefs(raw);
    if (!raw?.resolvedTheme && !getResolvedTheme(next.theme)) {
      void fetchResolvedTheme(next.theme, next);
    }
  });
}

/** Queries the current display geometry. */
export function displayInfo(): Promise<Display> {
  return call<Display>("display.info");
}

/** Queries the live compositor desktop frame rate (frames presented in the last 1s). */
export function desktopFps(): Promise<number> {
  return call<{ fps?: number }>("gpu.info").then(
    (r) => (typeof r?.fps === "number" && Number.isFinite(r.fps) ? Math.max(0, Math.round(r.fps)) : 0),
    () => 0,
  );
}

function wmCall(op: string, id: number): Promise<boolean> {
  return call<null>(`wm.${op}`, { id }).then(
    () => true,
    (error: Error) => {
      warn(`wm.${op}`)(error);
      refreshWindows();
      return false;
    },
  );
}

export const wm = {
  activate: (id: number) => wmCall("activate", id),
  minimize: (id: number) => wmCall("minimize", id),
  maximize: (id: number) => wmCall("maximize", id),
  restore: (id: number) => wmCall("restore", id),
  close: (id: number) => wmCall("close", id),
  setPolicy: (opts: {
    mode: "desktop" | "mobile" | "kiosk";
    stripDecorations?: boolean;
    noImplicitMenubar?: boolean;
    autoMaximize?: boolean;
  }) => call<{ ok: boolean }>("wm.setPolicy", opts).catch(() => ({ ok: false })),
  setMinTarget: (id: number, rect: { x: number; y: number; width: number; height: number }) =>
    call<{ ok: boolean }>("wm.setMinTarget", {
      id,
      x: rect.x,
      y: rect.y,
      width: rect.width,
      height: rect.height,
    }).catch(() => ({ ok: false })),
};

export function setDisplayInsets(opts: {
  top?: number;
  bottom?: number;
  left?: number;
  right?: number;
}) {
  return call<{ ok: boolean }>("display.setInsets", opts).catch(() => ({ ok: false }));
}

/** Starts `path` with `args`, detached from the shell. */
export function launch(path: string, args: string[] = []): Promise<{ pid: number }> {
  return call<{ pid: number }>("sys.launch", { path, args });
}

export function readText(path: string): Promise<FileText> {
  return call<FileText>("fs.read", { path });
}

/** Paints `image` (an EwokOS path) under window `window`'s content. */
export function setBackground(window: string, image: string | null, fit: "cover" | "contain" | "fill" = "cover") {
  return call<null>("window.background", { window, image, fit }).catch(warn("window.background"));
}

/** Applies or clears Desk Protocol v1.2 frosted-glass backdrop on one named shell window. */
export function setWindowBackdrop(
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

/** Smoothly animates translation/scale/opacity on one named shell window via deskd. */
export function setWindowTransform(
  window: string,
  opts: {
    tx?: number;
    ty?: number;
    scaleX?: number;
    scaleY?: number;
    opacity?: number;
    durationMs?: number;
    ease?: "out" | "spring";
  },
) {
  return call<{ ok?: boolean }>("window.setTransform", {
    window,
    tx: opts.tx ?? 0,
    ty: opts.ty ?? 0,
    scaleX: opts.scaleX ?? 1,
    scaleY: opts.scaleY ?? 1,
    opacity: opts.opacity ?? 255,
    durationMs: opts.durationMs ?? 0,
    ease: opts.ease ?? "out",
  }).catch(() => {});
}
