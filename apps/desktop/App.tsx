// The EwokOS desktop shell, an NSH app like any other: deskd knows nothing
// of it. Zygote COW-forks `/bin/nsh --shell` (which loads `/apps/desktop`) at boot
// and this app opens its windows: the desktop (wallpaper), the menu bar,
// the Dock, and their menus. Another shell (a watch face, a phone home
// screen) is another app in apps/ started the same way.
//
// The windows open once the runtime publishes the display geometry; Dock
// items come from /etc/desk/shell.json.

import { effect, mount, signal } from "nsh";
import { Window } from "nsh/desktop";
import { About } from "./About";
import { type DockItem, loadConfig, matches, type ShellConfig } from "./config";
import { ControlCenter } from "./ControlCenter";
import { Desktop, DESKTOP_WINDOW } from "./Desktop";
import { Dock, windowOf } from "./Dock";
import { MenuBar } from "./MenuBar";
import { VirtualKeyboard } from "./shared/keyboard";
import { wallpaperIdForPath, wallpaperImageFor } from "./shared/wallpapers";
import {
  connect,
  display,
  launch,
  mergePrefs,
  prefs,
  readText,
  type Rect,
  setBackground,
  setDisplayInsets,
  tokens,
  windows,
  wm,
} from "./system";

connect();
void setDisplayInsets({ top: 0, bottom: 0, left: 0, right: 0 });
void wm.setPolicy({
  mode: "desktop",
  stripDecorations: false,
  noImplicitMenubar: false,
  autoMaximize: false,
});

const config = signal<ShellConfig | null>(null);
const about = signal(false);
const controlCenterOpen = signal(false);
const keyboardOpen = signal(false);
let controlCenterDismissedAt = 0;
let loading = false;

effect(() => {
  if (display() === null || config() !== null || loading) return;
  loading = true;
  Promise.all([
    loadConfig(),
    readText("/etc/desk/settings.json").catch(() => null),
    readText("/tmp/desk-settings.json").catch(() => null),
    readText("/etc/desk/theme.json").catch(() => null),
    readText("/tmp/desk-theme.txt").catch(() => null),
  ]).then(([c, saved, liveSaved, themeFile, themeTxt]) => {
    const base: Record<string, unknown> = {
      desktopTitle: c.desktop.title,
      desktopSubtitle: c.desktop.subtitle,
      wallpaperFit: c.wallpaper?.fit ?? "cover",
      wallpaperPreset: c.wallpaper ? (wallpaperIdForPath(c.wallpaper.image) ?? "starwars") : "deep-space",
    };
    if (themeFile?.ok && themeFile.text) {
      try {
        const tj = JSON.parse(themeFile.text) as { theme?: string };
        if (typeof tj.theme === "string" && tj.theme) base.theme = tj.theme;
      } catch {}
    }
    if (saved?.ok && saved.text) {
      try {
        Object.assign(base, JSON.parse(saved.text));
      } catch {}
    }
    if (liveSaved?.ok && liveSaved.text) {
      try {
        Object.assign(base, JSON.parse(liveSaved.text));
      } catch {}
    }
    if (themeTxt?.ok && themeTxt.text?.trim()) {
      base.theme = themeTxt.text.trim();
    }
    // Apply final merged wallpaper/theme prefs BEFORE setting `config` so the
    // wallpaper sync effect fires once with the active preset (never decoding
    // the fallback wallpaper first).
    mergePrefs(base);
    config.set(c);
  });
});

let lastBgKey: string | null = null;
effect(() => {
  const c = config();
  if (!c) return;
  const p = prefs();
  const img = wallpaperImageFor(p.wallpaperPreset, c.wallpaper?.image);
  const key = `${img ?? ""}::${p.wallpaperFit}`;
  if (key === lastBgKey) return;
  lastBgKey = key;
  setBackground(DESKTOP_WINDOW, img, p.wallpaperFit);
});

function launchItem(item: DockItem) {
  return launch(item.app, item.args).catch((error: Error) => {
    console.warn(`shell: launching ${item.app}: ${error.message}`);
    throw error;
  });
}

function openItem(item: DockItem) {
  const existing = windowOf(item, windows());
  if (existing !== null) {
    const action = existing.state === "minimized" ? wm.restore(existing.id) : wm.activate(existing.id);
    action.then((ok) => {
      if (!ok && !windows().some((w) => matches(item, w))) launchItem(item);
    });
    return;
  }
  launchItem(item);
}

function openAbout() {
  if (about()) {
    Window.get("about")?.focus();
  } else {
    about.set(true);
  }
}

/** The display minus what nothing should cover (a cutout, a round edge). */
const area = (): Rect => display()!.safe;

function toggleControlCenter() {
  if (Date.now() - controlCenterDismissedAt < 350) {
    controlCenterDismissedAt = 0;
    return;
  }
  controlCenterOpen.set(!controlCenterOpen());
}

function closeControlCenter(byDismiss = false) {
  if (!controlCenterOpen()) return;
  if (byDismiss) controlCenterDismissedAt = Date.now();
  controlCenterOpen.set(false);
}

// The root declares a window from the first render (About, closed), so the
// app has no implicit main window: every window is one of these.
function Shell() {
  return (
    <>
      <About open={about()} onOpenChange={about.set} />
      <ControlCenter
        open={controlCenterOpen}
        area={() => display()?.safe ?? { x: 0, y: 0, width: 1024, height: 768 }}
        dock={config()?.dock ?? []}
        keyboardOpen={keyboardOpen}
        onToggleKeyboard={() => keyboardOpen.set(!keyboardOpen())}
        onLaunch={openItem}
        onClose={closeControlCenter}
      />
      <VirtualKeyboard
        open={keyboardOpen}
        displayWidth={() => display()?.width ?? 1024}
        displayHeight={() => display()?.height ?? 768}
        tokens={tokens}
        onClose={() => keyboardOpen.set(false)}
      />
      <If when={display() !== null && config() !== null}>
        <Desktop display={display()!} config={config()!} />
        <MenuBar
          area={area()}
          dock={config()!.dock}
          onLaunch={openItem}
          onAbout={openAbout}
          controlCenterOpen={controlCenterOpen}
          onToggleControlCenter={toggleControlCenter}
        />
        <Dock area={area()} items={config()!.dock} onLaunch={launchItem} />
      </If>
    </>
  );
}

mount(Shell);
