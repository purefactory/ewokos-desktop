// The EwokOS desktop shell, an NSH app like any other: deskd knows nothing
// of it. Zygote COW-forks `/bin/nsh --shell` (which loads `/apps/desktop`) at boot
// and this app opens its windows: the desktop (wallpaper), the menu bar,
// the Dock, and their menus. Another shell (a watch face, a phone home
// screen) is another app in apps/ started the same way.
//
// The windows open once the runtime publishes the display geometry; Dock
// items come from /etc/desk/shell.json.

import { effect, host, mount, signal } from "nsh";
import { Window } from "nsh/desktop";
import { About } from "./About";
import { type DockItem, loadConfig, matches, type ShellConfig } from "./config";
import { ControlCenter } from "./ControlCenter";
import { Desktop, DESKTOP_WINDOW } from "./Desktop";
import { Dock, windowOf } from "./Dock";
import { MenuBar } from "./MenuBar";
import { StartMenu } from "./StartMenu";
import { CandidatePopup } from "./shared/ime";
import { createVirtualKeyboardController, VirtualKeyboard } from "./shared/keyboard";
import { fetchResolvedTheme } from "./shared/theme";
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
import { resolveDockTheme, resolveEffectiveWallpaper, resolveMenuBarTheme } from "./theme";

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
const startMenuOpen = signal(false);
const startAnchorX = signal<number | null>(null);
const keyboard = createVirtualKeyboardController();
let controlCenterDismissedAt = 0;
let startMenuDismissedAt = 0;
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
    void fetchResolvedTheme(prefs().theme, prefs());
    config.set(c);
  });
});

let lastBgKey: string | null = null;
effect(() => {
  const c = config();
  if (!c) return;
  const p = prefs();
  const effectiveWp = resolveEffectiveWallpaper(p);
  const img = wallpaperImageFor(effectiveWp, c.wallpaper?.image);
  const key = `${img ?? ""}::${p.wallpaperFit}`;
  if (key === lastBgKey) return;
  lastBgKey = key;
  setBackground(DESKTOP_WINDOW, img, p.wallpaperFit);
});

const showMenuBar = () => resolveMenuBarTheme(prefs()).visible;
const isFullTaskbar = () => resolveDockTheme(prefs()).dockLayout === "full-taskbar";

let lastInsetKey = "";
effect(() => {
  const top = showMenuBar() ? 28 : 0;
  const dockVis = (prefs().dockMode ?? "show") === "show";
  const bottom = isFullTaskbar() && dockVis ? 48 : 0;
  const k = `${top}:${bottom}`;
  if (k === lastInsetKey) return;
  lastInsetKey = k;
  void setDisplayInsets({ top, bottom, left: 0, right: 0 });
  if (!isFullTaskbar() && startMenuOpen()) startMenuOpen.set(false);
});

const sessionTick = signal(0);
host.on("ewok.session.changed", () => {
  sessionTick.set(sessionTick() + 1);
});

effect(() => {
  sessionTick();
  if (display() === null || config() === null) return;
  void wm.setPolicy({
    mode: "desktop",
    stripDecorations: false,
    noImplicitMenubar: !showMenuBar(),
    autoMaximize: false,
  });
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

function toggleStartMenu() {
  if (Date.now() - startMenuDismissedAt < 350) {
    startMenuDismissedAt = 0;
    return;
  }
  if (controlCenterOpen()) controlCenterOpen.set(false);
  startMenuOpen.set(!startMenuOpen());
}

function closeStartMenu(byDismiss = false) {
  if (!startMenuOpen()) return;
  if (byDismiss) startMenuDismissedAt = Date.now();
  startMenuOpen.set(false);
}

// The root declares a window from the first render (About, closed), so the
// app has no implicit main window: every window is one of these.
function Shell() {
  return (
    <>
      <About open={about()} onOpenChange={about.set} />
      <StartMenu
        open={startMenuOpen}
        area={() => display()?.safe ?? { x: 0, y: 0, width: 1024, height: 768 }}
        anchorX={startAnchorX}
        dock={config()?.dock ?? []}
        onLaunch={openItem}
        onAbout={openAbout}
        onClose={closeStartMenu}
      />
      <ControlCenter
        open={controlCenterOpen}
        area={() => display()?.safe ?? { x: 0, y: 0, width: 1024, height: 768 }}
        dock={config()?.dock ?? []}
        keyboardOpen={keyboard.open}
        onToggleKeyboard={keyboard.toggle}
        onLaunch={openItem}
        onClose={closeControlCenter}
      />
      <VirtualKeyboard
        open={keyboard.open}
        displayWidth={() => display()?.width ?? 1024}
        displayHeight={() => display()?.height ?? 768}
        tokens={tokens}
        topInset={() => (showMenuBar() ? 28 : 0)}
        onClose={keyboard.close}
      />
      <CandidatePopup
        keyboardOpen={keyboard.open}
        displayWidth={() => display()?.width ?? 1024}
        displayHeight={() => display()?.height ?? 768}
        tokens={tokens}
      />
      <If when={display() !== null && config() !== null}>
        <Desktop display={display()!} config={config()!} />
        <If when={showMenuBar()}>
          <MenuBar
            area={area()}
            dock={config()!.dock}
            onLaunch={openItem}
            onAbout={openAbout}
            controlCenterOpen={controlCenterOpen}
            onToggleControlCenter={toggleControlCenter}
            keyboardOpen={keyboard.open}
            onToggleKeyboard={keyboard.toggle}
          />
        </If>
        <Dock
          area={area()}
          items={config()!.dock}
          onLaunch={launchItem}
          startMenuOpen={startMenuOpen}
          onToggleStartMenu={toggleStartMenu}
          onStartAnchorX={(x) => {
            if (startAnchorX() !== x) startAnchorX.set(x);
          }}
          controlCenterOpen={controlCenterOpen}
          onToggleControlCenter={toggleControlCenter}
          onAbout={openAbout}
        />
      </If>
    </>
  );
}

mount(Shell);
