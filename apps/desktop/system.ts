// The EwokOS system services as the shell uses them: one typed function per
// `ewok.*` host call (platform/src/services.rs has the table) and two
// signals the host keeps current, the display and the window list.
//
// Every call needs `"host": ["ewok.*"]` (or the names) in nsh.json.

import { host, signal } from "nsh";

export interface Rect {
  x: number;
  y: number;
  width: number;
  height: number;
}

export interface Display {
  width: number;
  height: number;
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
  wallpaperPreset: string;
  wallpaperFit: "cover" | "contain" | "fill";
  showDesktopTitle: boolean;
  desktopTitle: string;
  desktopSubtitle: string;
  menuBarStyle: "auto" | "dark" | "light";
  dockStyle: "auto" | "dark" | "light";
}

export const DEFAULT_PREFS: ShellPrefs = {
  theme: "macos-dark",
  accent: "#0a84ff",
  wallpaperPreset: "starwars",
  wallpaperFit: "cover",
  showDesktopTitle: true,
  desktopTitle: "EwokOS",
  desktopSubtitle: "A long time ago in a galaxy far, far away…",
  menuBarStyle: "auto",
  dockStyle: "auto",
};

/** The display geometry published by `/bin/nsh`. */
export const display = signal<Display | null>(null);
/** Every app's taskbar windows. */
export const windows = signal<WinInfo[]>([]);
/** Live system appearance & desktop preferences. */
export const prefs = signal<ShellPrefs>(DEFAULT_PREFS);

export function mergePrefs(raw: Partial<ShellPrefs> | null | undefined): ShellPrefs {
  const cur = prefs();
  if (!raw || typeof raw !== "object") return cur;
  const next: ShellPrefs = {
    theme: typeof raw.theme === "string" && raw.theme ? raw.theme : cur.theme,
    accent: typeof raw.accent === "string" && raw.accent ? raw.accent : cur.accent,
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

/** Subscribes to display geometry (`ewok.connected`) and live window list updates. */
export function connect(): void {
  host.on("ewok.connected", (data) => {
    display.set((data as { display: Display }).display);
    refreshWindows();
  });
  host.on("ewok.wm.windows", (data) => windows.set((data as { windows: WinInfo[] }).windows));
  host.on("ewok.settings.changed", (data) => {
    mergePrefs(data as Partial<ShellPrefs>);
  });
}

/** Queries the current display geometry. */
export function displayInfo(): Promise<Display> {
  return call<Display>("display.info");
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
};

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
