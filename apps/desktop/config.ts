// The shell's configuration: /etc/desk/shell.json on EwokOS.
//
//   {
//     "version": 2,
//     "wallpaper": { "image": "/usr/system/wallpapers/starwars.jpg", "fit": "cover" },
//     "desktop": { "title": "EwokOS", "subtitle": "…" },
//     "dock": { "items": [
//       { "id": "finder", "label": "Finder", "icon": "finder",
//         "app": "/bin/nsh", "args": ["--app-id", "finder", "/apps/finder"],
//         "appId": "finder" },
//       { "id": "taskmgr", "label": "Task Manager", "icon": "taskmgr",
//         "app": "/bin/taskmgr", "args": [], "appId": "taskmgr" }
//     ] }
//   }
//
// A running window belongs to an item when its app id is the item's
// `appId` (by default the program's file name) and, when the item has a
// `title`, its title is that.

import { readText } from "./system";

export interface DockItem {
  id: string;
  label: string;
  /** A name in icons.ts (`finder`, `terminal`, …); the label's initial otherwise. */
  icon: string;
  app: string;
  args: string[];
  appId: string;
  title?: string;
  /** `end` items sit after the separator (Trash). */
  section: "apps" | "end";
}

export interface ShellConfig {
  wallpaper: { image: string; fit: "cover" | "contain" | "fill" } | null;
  desktop: { title: string; subtitle: string };
  dock: DockItem[];
}

export const CONFIG_PATH = "/etc/desk/shell.json";

const nshApp = (id: string, label: string, appPath: string): DockItem => ({
  id,
  label,
  icon: id,
  app: "/bin/nsh",
  args: ["--app-id", id, appPath],
  appId: id,
  section: "apps",
});

export const DEFAULT_CONFIG: ShellConfig = {
  wallpaper: { image: "/usr/system/wallpapers/starwars.jpg", fit: "cover" },
  desktop: { title: "EwokOS", subtitle: "A long time ago in a galaxy far, far away…" },
  dock: [
    nshApp("finder", "Finder", "/apps/finder"),
    nshApp("terminal", "Terminal", "/apps/terminal"),
    nshApp("hello", "Hello", "/apps/hello"),
    {
      id: "taskmgr",
      label: "Task Manager",
      icon: "taskmgr",
      app: "/bin/taskmgr",
      args: [],
      appId: "taskmgr",
      section: "apps",
    },
  ],
};

const basename = (path: string) => path.slice(path.lastIndexOf("/") + 1);
const strings = (v: unknown): string[] | null =>
  Array.isArray(v) && v.every((s) => typeof s === "string") ? (v as string[]) : null;
const text = (v: unknown, fallback: string) => (typeof v === "string" && v !== "" ? v : fallback);

function dockItem(raw: Record<string, unknown>): DockItem | null {
  const app = raw.app;
  if (typeof app !== "string" || !app.startsWith("/")) return null;
  const label = text(raw.label, basename(app));
  const id = text(raw.id, label.toLowerCase());
  return {
    id,
    label,
    icon: text(raw.icon, id),
    app,
    args: strings(raw.args) ?? [],
    appId: text(raw.appId, basename(app)),
    title: typeof raw.title === "string" ? raw.title : undefined,
    section: raw.section === "end" ? "end" : "apps",
  };
}

export function parseConfig(json: string): ShellConfig {
  const raw = JSON.parse(json) as Record<string, any>;
  const items = raw.dock?.items;
  const dock = Array.isArray(items) ? items.map(dockItem).filter((i): i is DockItem => i !== null) : null;
  const wp = raw.wallpaper;
  return {
    wallpaper:
      wp === null
        ? null
        : typeof wp?.image === "string"
          ? { image: wp.image, fit: wp.fit === "contain" || wp.fit === "fill" ? wp.fit : "cover" }
          : DEFAULT_CONFIG.wallpaper,
    desktop: {
      title: text(raw.desktop?.title, DEFAULT_CONFIG.desktop.title),
      subtitle: typeof raw.desktop?.subtitle === "string" ? raw.desktop.subtitle : DEFAULT_CONFIG.desktop.subtitle,
    },
    dock: dock && dock.length > 0 ? dock : DEFAULT_CONFIG.dock,
  };
}

/** The configuration on the device, or the defaults when it is missing or bad. */
export async function loadConfig(): Promise<ShellConfig> {
  try {
    const file = await readText(CONFIG_PATH);
    if (!file.ok || file.text === undefined) return DEFAULT_CONFIG;
    return parseConfig(file.text);
  } catch (error) {
    console.warn(`shell: ${CONFIG_PATH}: ${(error as Error).message}; using defaults`);
    return DEFAULT_CONFIG;
  }
}

function shortAppId(id: string): string {
  const dot = id.lastIndexOf(".");
  return (dot >= 0 ? id.slice(dot + 1) : id).toLowerCase();
}

export function matches(item: DockItem, win: { app: string; title: string }): boolean {
  const appMatch =
    win.app === item.appId || shortAppId(win.app) === shortAppId(item.appId);
  return appMatch && (item.title === undefined || win.title === item.title);
}
