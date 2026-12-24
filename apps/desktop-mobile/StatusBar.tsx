// iOS / iPadOS Status Bar (PANEL, top safe-area inset).
// Pull down or tap the top-right status cluster to open Control Center.

import { cleanup, effect, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { GLYPHS, GLYPHS_DARK } from "./shared/icons";
import { displayWindowTitle, queryDesktopFps, shellPrefs, shellTokens, shellWindows } from "./shared/shell";

export const STATUS_BAR_H = 34;

export interface StatusBarProps {
  width: () => number;
  cancelTick: () => number;
  onOpenShade: () => void;
  onGoHome: () => void;
}

function formatTime(d: Date): string {
  return `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`;
}

function useDesktopFps() {
  const fps = signal(0);
  let stopped = false;
  let busy = false;
  const poll = () => {
    if (stopped || busy) return;
    busy = true;
    queryDesktopFps().then(
      (n) => {
        busy = false;
        if (!stopped && n !== fps()) fps.set(n);
      },
      () => {
        busy = false;
      },
    );
  };
  poll();
  const timer = setInterval(poll, 500);
  cleanup(() => {
    stopped = true;
    clearInterval(timer);
  });
  return fps;
}

export function StatusBar(props: StatusBarProps) {
  const clock = signal(formatTime(new Date()));
  const fps = useDesktopFps();
  let timer: ReturnType<typeof setTimeout> | null = null;
  let disposed = false;

  const scheduleClock = () => {
    if (disposed) return;
    const now = new Date();
    clock.set(formatTime(now));
    // During early boot before timed sets wall clock (year < 2000), poll every 1s
    // so 08:00 updates immediately; once synced, wake only at minute boundaries.
    const delayMs =
      now.getFullYear() < 2000
        ? 1_000
        : Math.max(1_000, (60 - now.getSeconds()) * 1_000 - now.getMilliseconds() + 50);
    timer = setTimeout(scheduleClock, delayMs);
  };
  scheduleClock();
  cleanup(() => {
    disposed = true;
    if (timer !== null) {
      clearTimeout(timer);
      timer = null;
    }
  });

  let pullActive = false;

  let seenCancelTick = props.cancelTick();
  effect(() => {
    const t = props.cancelTick();
    if (t !== seenCancelTick) {
      seenCancelTick = t;
      pullActive = false;
    }
  });

  const activeApp = () => shellWindows().find((w) => w.state !== "minimized");
  const hasActiveApp = () => Boolean(activeApp());

  const activeAppTitle = () => {
    const focused = shellWindows().find((w) => w.focused && w.state !== "minimized");
    return focused ? displayWindowTitle(focused) : "";
  };

  const isLightSurface = () => {
    const barStyle = shellPrefs().menuBarStyle;
    if (barStyle === "light") return true;
    if (barStyle === "dark") return false;
    return hasActiveApp() && shellTokens()["--is-light"];
  };
  const isFluent = () => shellTokens()["--ui-style"] === "fluent";
  const fg = () => (isLightSurface() ? "#0f172a" : "#f8fafc");
  const mutedFg = () => (isLightSurface() ? "#475569" : "#94a3b8");
  const bg = () => {
    const barStyle = shellPrefs().menuBarStyle;
    if (hasActiveApp()) {
      if (isFluent()) return isLightSurface() ? "#F3F3F3" : "#202020";
      if (barStyle === "light") return "#F2F3F7";
      if (barStyle === "dark") return "#16171B";
      return shellTokens()["--bg-window"];
    }
    return "rgba(0,0,0,0.01)";
  };
  const glyphs = () => (isLightSurface() ? GLYPHS_DARK : GLYPHS);

  return (
    <Window
      id="mobile-statusbar"
      kind="panel"
      frame="none"
      defaultPosition={{ x: 0, y: 0 }}
      defaultSize={{ width: props.width(), height: STATUS_BAR_H }}
      transparent
      focusable={false}
      movable={false}
      resizable={false}
      taskbar={false}
      closable={false}
    >
      <View
        style={{
          width: "100%",
          height: STATUS_BAR_H,
          backgroundColor: bg(),
          flexDirection: "row",
          alignItems: "center",
          justifyContent: "space-between",
          paddingHorizontal: 20,
        }}
      >
        <View
          accessible={true}
          role="button"
          accessibilityLabel={activeAppTitle() ? `Return home from ${activeAppTitle()}` : "Home screen clock"}
          style={{ flexDirection: "row", alignItems: "center", gap: 8, height: STATUS_BAR_H }}
          onPress={props.onGoHome}
        >
          <Text
            style={{
              fontSize: 13,
              fontWeight: "700",
              color: fg(),
            }}
          >
            {clock()}
          </Text>
          <Text
            numberOfLines={1}
            style={{
              fontSize: 12,
              fontWeight: "500",
              color: mutedFg(),
            }}
          >
            {activeAppTitle()}
          </Text>
        </View>

        {/* iOS / iPadOS top-right Control Center trigger: tap or pull down */}
        <View
          accessible={true}
          role="button"
          accessibilityLabel="Open Control Center"
          style={{
            flexDirection: "row",
            alignItems: "center",
            gap: 10,
            height: STATUS_BAR_H,
            paddingLeft: 24,
          }}
          onTouch={(ev?: { phase?: string }) => {
            if (ev?.phase === "cancel") pullActive = false;
          }}
          onPressDown={() => {
            pullActive = true;
          }}
          onMouseLeave={() => {
            if (pullActive) {
              pullActive = false;
              props.onOpenShade();
            }
          }}
          onPressUp={() => {
            if (pullActive) {
              pullActive = false;
              props.onOpenShade();
            }
          }}
        >
          <Text style={{ fontSize: 12, fontWeight: "600", color: fg() }}>{`${fps()} fps`}</Text>
          <Image src={glyphs().wifi} style={{ width: 15, height: 15 }} />
          <Image src={glyphs().battery} style={{ width: 18, height: 14 }} />
          <Image src={glyphs().controls} style={{ width: 15, height: 15 }} />
        </View>
      </View>
    </Window>
  );
}
