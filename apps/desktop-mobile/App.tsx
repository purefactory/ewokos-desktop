// EwokOS Mobile / iPadOS-style Touch Shell (`/apps/desktop-mobile`).
//
// An independent first-class shell plugin (`role: "shell"`) coexisting alongside
// `/apps/desktop`. Uses Desk Protocol v1.3:
//   - DESK_WM_POLICY_MOBILE (auto-maximize normal windows, hide desktop titlebars)
//   - Top safe-area inset for StatusBar only (bottom inset = 0 so apps render
//     full-bleed without conflicting with host iPad / iPhone home indicator bars)
//   - Right-edge translucent circular AssistiveTouch control button + quick menu
//   - System edge gesture grabs (edge_bottom -> Home/Recents, edge_top -> Control Center,
//     edge_left -> Back / previous app)

import { effect, host, mount, signal } from "nsh";
import { Window } from "nsh/desktop";
import {
  type AssistiveAnchor,
  AssistiveButton,
  AssistiveMenu,
  computeAssistiveButtonBounds,
  computeAssistiveMenuBounds,
  DEFAULT_ASSISTIVE_ANCHOR,
  snapAssistiveAnchor,
} from "./AssistiveButton";
import { computeControlShadeBounds, ControlShade } from "./ControlShade";
import { HomeScreen } from "./HomeScreen";
import { computeRecentsBounds, RecentsOverlay } from "./RecentsOverlay";
import { CandidatePopup } from "./shared/ime";
import { createVirtualKeyboardController, VirtualKeyboard } from "./shared/keyboard";
import {
  type AppEntry,
  connectShell,
  type GestureEvent,
  launchApp as launchRegistryApp,
  mergeShellPrefs,
  refreshShellApps,
  refreshShellWindows,
  shellApps,
  shellDisplay,
  shellDisplayApi,
  shellGesture,
  shellPrefs,
  shellReadText,
  shellSetBackground,
  shellTokens,
  shellWindows,
  shellWm,
} from "./shared/shell";
import { WALLPAPERS } from "./shared/wallpapers";
import { STATUS_BAR_H, StatusBar } from "./StatusBar";

function MobileShell() {
  const showRecents = signal(false);
  const showShade = signal(false);
  const keyboard = createVirtualKeyboardController();
  const showAssistiveMenu = signal(false);
  const assistiveAnchor = signal<AssistiveAnchor>(DEFAULT_ASSISTIVE_ANCHOR);
  const gestureCancelTick = signal(0);

  const width = () => shellDisplay()?.width ?? 420;
  const height = () => shellDisplay()?.height ?? 912;

  const closeOverlays = () => {
    showRecents.set(false);
    showShade.set(false);
    showAssistiveMenu.set(false);
  };

  const launchApp = (app: AppEntry) => {
    closeOverlays();
    void launchRegistryApp(app);
  };

  const goHome = () => {
    closeOverlays();
    for (const w of shellWindows()) {
      if (w.state !== "minimized") {
        void shellWm.minimize(w.id);
      }
    }
  };

  const openRecents = () => {
    showShade.set(false);
    showAssistiveMenu.set(false);
    if (shellWindows().length === 0) {
      // No open apps: return directly to Home instead of showing an empty overlay.
      goHome();
      void refreshShellWindows();
      return;
    }
    showRecents.set(true);
    void refreshShellWindows();
  };

  // Automatically return Home if the last app closes while Recents is open.
  effect(() => {
    if (showRecents() && shellWindows().length === 0) {
      goHome();
    }
  });

  const openShade = () => {
    showRecents.set(false);
    showAssistiveMenu.set(false);
    showShade.set(true);
  };

  const toggleAssistiveMenu = () => {
    showRecents.set(false);
    showShade.set(false);
    showAssistiveMenu.set(!showAssistiveMenu());
  };

  const cycleApp = (delta: number) => {
    const wins = shellWindows();
    if (wins.length === 0) return;
    const focusedIdx = wins.findIndex((w) => w.focused);
    const nextIdx =
      focusedIdx < 0
        ? 0
        : (focusedIdx + delta + wins.length) % wins.length;
    const target = wins[nextIdx];
    if (target) {
      closeOverlays();
      if (target.state === "minimized") {
        void shellWm.restore(target.id);
      }
      void shellWm.activate(target.id);
    }
  };

  const handleBackGesture = () => {
    if (showRecents() || showShade() || showAssistiveMenu()) {
      closeOverlays();
      return;
    }
    const wins = shellWindows();
    const active = wins.find((w) => w.focused && w.state !== "minimized");
    if (!active) return;
    if (wins.length > 1) {
      cycleApp(-1);
    } else {
      goHome();
    }
  };

  const handleGesture = (g: GestureEvent) => {
    gestureCancelTick.set(gestureCancelTick() + 1);

    if (g.kind === "edge_bottom") {
      if (g.phase === "end" || g.phase === "discrete") {
        if (Math.abs(g.dy) > 90) {
          openRecents();
        } else {
          goHome();
        }
      }
    } else if (g.kind === "edge_top" && (g.phase === "end" || g.phase === "discrete")) {
      if (g.x >= width() * 0.45) {
        openShade();
      }
    } else if (g.kind === "edge_left" && (g.phase === "end" || g.phase === "discrete")) {
      handleBackGesture();
    }
  };

  connectShell({
    formFactor: (d) => (Math.min(d.width, d.height) >= 640 ? "tablet" : "mobile"),
    onGesture: handleGesture,
  });

  // Snap the draggable AssistiveButton to the nearest left/right screen edge
  // once deskd finishes an interactive move, and clear local press state.
  host.on(
    "ewok.window.moved",
    (ev: { window?: string; x?: number; y?: number }) => {
      if (ev?.window !== "mobile-assistive") return;
      if (typeof ev.x !== "number" || typeof ev.y !== "number") return;
      const d = shellDisplay();
      if (!d || d.width <= 0 || d.height <= 0) return;
      const snapped = snapAssistiveAnchor(ev.x, ev.y, d.width, d.height);
      const cur = assistiveAnchor();
      const changed =
        cur.side !== snapped.side || Math.abs(cur.yRatio - snapped.yRatio) > 0.002;
      if (changed) {
        assistiveAnchor.set(snapped);
      }
      gestureCancelTick.set(gestureCancelTick() + 1);
      const b = computeAssistiveButtonBounds(d.width, d.height, snapped);
      if (Math.abs(b.x - ev.x) > 1 || Math.abs(b.y - ev.y) > 1) {
        Window.get("mobile-assistive")?.setBounds({
          origin: { x: b.x, y: b.y },
          size: { width: b.width, height: b.height },
        });
      }
    },
  );

  // Fallback display query for host-side unit tests that do not emit ewok.connected.
  void shellDisplayApi.info().then((d) => {
    if (d && d.width > 0 && d.height > 0 && shellDisplay() === null) {
      shellDisplay.set(d);
      if (shellApps().length === 0) {
        const ff = Math.min(d.width, d.height) >= 640 ? "tablet" : "mobile";
        void refreshShellApps(ff);
        void refreshShellWindows();
      }
    }
  });

  // Configure Desk Protocol v1.3 Mobile WM policy: top inset for StatusBar only,
  // zero bottom inset so apps render full-bleed without colliding with host home bars.
  void shellWm.setPolicy({
    mode: "mobile",
    stripDecorations: true,
    noImplicitMenubar: true,
    autoMaximize: true,
  });
  void shellDisplayApi.setInsets({
    top: STATUS_BAR_H,
    bottom: 0,
    left: 0,
    right: 0,
  });
  void shellGesture.grab("edge_bottom", 1);
  void shellGesture.grab("edge_top", 1);
  void shellGesture.grab("edge_left", 1);

  // Load persisted appearance preferences (/tmp/desk-settings.json -> /etc/desk/settings.json)
  // before binding the wallpaper so we never eagerly decode the default wallpaper when another
  // photo preset or solid Studio backdrop is configured.
  const prefsLoaded = signal(false);
  void shellReadText("/tmp/desk-settings.json")
    .catch(() => ({ ok: false as const }))
    .then((r) => {
      if (r.ok && r.text) {
        try {
          mergeShellPrefs(JSON.parse(r.text));
          prefsLoaded.set(true);
          return;
        } catch {}
      }
      return shellReadText("/etc/desk/settings.json")
        .catch(() => ({ ok: false as const }))
        .then((r2) => {
          if (r2.ok && r2.text) {
            try {
              mergeShellPrefs(JSON.parse(r2.text));
            } catch {}
          }
          prefsLoaded.set(true);
        });
    });

  // Sync only the active wallpaper preset to the mobile Desktop layer once mounted & loaded.
  let lastBgKey: string | null = null;
  effect(() => {
    const d = shellDisplay();
    if (!d || !prefsLoaded()) return;
    const p = shellPrefs();
    const wp = WALLPAPERS.find((w) => w.id === p.wallpaperPreset) ?? WALLPAPERS[0];
    const img = wp?.image ?? null;
    const key = `${img ?? ""}::${p.wallpaperFit}`;
    if (key === lastBgKey) return;
    lastBgKey = key;
    void shellSetBackground("desktop", img, p.wallpaperFit);
  });

  // Keep core shell windows and minimize animation target synced to display dimensions across rotations.
  effect(() => {
    const d = shellDisplay();
    if (!d || d.width <= 0 || d.height <= 0) return;
    Window.get("desktop")?.setBounds({
      origin: { x: 0, y: 0 },
      size: { width: d.width, height: d.height },
    });
    Window.get("mobile-statusbar")?.setBounds({
      origin: { x: 0, y: 0 },
      size: { width: d.width, height: STATUS_BAR_H },
    });
    if (showRecents()) {
      const rb = computeRecentsBounds(d.width, d.height);
      Window.get("mobile-recents")?.setBounds({
        origin: { x: rb.x, y: rb.y },
        size: { width: rb.width, height: rb.height },
      });
    }
    if (showShade()) {
      const sb = computeControlShadeBounds(d.width, d.height);
      Window.get("mobile-shade")?.setBounds({
        origin: { x: sb.x, y: sb.y },
        size: { width: sb.width, height: sb.height },
      });
    }
    void shellWm.setPolicy({
      mode: "mobile",
      stripDecorations: true,
      noImplicitMenubar: true,
      autoMaximize: true,
      minTarget: {
        x: Math.max(0, Math.floor((d.width - 96) / 2)),
        y: Math.max(STATUS_BAR_H, d.height - 84),
        w: 96,
        h: 60,
      },
    });
  });

  // Keep AssistiveButton and AssistiveMenu synced to both display geometry and dragged edge anchor.
  effect(() => {
    const d = shellDisplay();
    if (!d || d.width <= 0 || d.height <= 0) return;
    const anchor = assistiveAnchor();
    const ab = computeAssistiveButtonBounds(d.width, d.height, anchor);
    Window.get("mobile-assistive")?.setBounds({
      origin: { x: ab.x, y: ab.y },
      size: { width: ab.width, height: ab.height },
    });
    if (showAssistiveMenu()) {
      const mb = computeAssistiveMenuBounds(d.width, d.height, anchor);
      Window.get("mobile-assistive-menu")?.setBounds({
        origin: { x: mb.x, y: mb.y },
        size: { width: mb.width, height: mb.height },
      });
    }
  });

  // Declare popup windows at the root from the very first render (initially closed),
  // matching apps/desktop/App.tsx, so nsh-core never synthesizes an implicit Normal
  // main window while waiting for the initial display geometry from ewok.connected.
  return (
    <>
      <RecentsOverlay
        open={showRecents}
        width={width}
        height={height}
        onClose={() => showRecents.set(false)}
        onGoHome={goHome}
      />

      <ControlShade
        open={showShade}
        width={width}
        height={height}
        keyboardOpen={keyboard.open}
        onToggleKeyboard={keyboard.toggle}
        onClose={() => showShade.set(false)}
        onLaunchApp={launchApp}
      />

      <VirtualKeyboard
        open={keyboard.open}
        displayWidth={width}
        displayHeight={height}
        tokens={shellTokens}
        topInset={() => STATUS_BAR_H}
        onClose={keyboard.close}
      />

      <CandidatePopup
        keyboardOpen={keyboard.open}
        displayWidth={width}
        displayHeight={height}
        tokens={shellTokens}
      />

      <AssistiveMenu
        open={showAssistiveMenu}
        width={width}
        height={height}
        anchor={assistiveAnchor}
        onClose={() => showAssistiveMenu.set(false)}
        onGoHome={goHome}
        onOpenRecents={openRecents}
        onOpenShade={openShade}
        onBack={handleBackGesture}
      />

      <If when={shellDisplay() !== null}>
        <Window
          id="desktop"
          level="desktopIcon"
          frame="none"
          defaultPosition={{ x: 0, y: 0 }}
          defaultSize={{ width: width(), height: height() }}
          focusable={false}
          movable={false}
          resizable={false}
          minimizable={false}
          maximizable={false}
          closable={false}
          taskbar={false}
          shadow={false}
        >
          <HomeScreen
            width={width}
            height={height}
            topInset={STATUS_BAR_H}
            bottomInset={0}
            onLaunchApp={launchApp}
          />
        </Window>

        <StatusBar
          width={width}
          cancelTick={gestureCancelTick}
          onOpenShade={openShade}
          onGoHome={goHome}
        />

        <AssistiveButton
          width={width}
          height={height}
          anchor={assistiveAnchor}
          menuOpen={showAssistiveMenu}
          cancelTick={gestureCancelTick}
          onToggleMenu={toggleAssistiveMenu}
          onCloseMenu={() => showAssistiveMenu.set(false)}
          onGoHome={goHome}
          onOpenRecents={openRecents}
        />
      </If>
    </>
  );
}

mount(MobileShell);
