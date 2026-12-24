// The desktop: a window under every other (`level: "desktopIcon"`) that
// fills the display. The runtime paints the wallpaper under its content
// (`ewok.window.background`); the content is the centered title.

import { effect, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import type { ShellConfig } from "./config";
import { isPhotoWallpaper } from "./shared/wallpapers";
import { type Display, display, prefs } from "./system";
import { resolveEffectiveWallpaper, shouldShowDesktopTitle, theme } from "./theme";

export const DESKTOP_WINDOW = "desktop";

const t = theme.desktop;

const BACKDROPS: Record<string, { bg: string; glow: string; text: string; subtle: string }> = {
  "deep-space": { bg: "#090d16", glow: "#172544", text: "#F5F7FA", subtle: "#9AA6C0" },
  "aurora-night": { bg: "#071819", glow: "#134245", text: "#ECFDF5", subtle: "#86C5BA" },
  "silver-mist": { bg: "#E5EAF2", glow: "#CFD9EA", text: "#1D1D1F", subtle: "#515154" },
  "ocean-dusk": { bg: "#10162B", glow: "#2B2252", text: "#F4F3FF", subtle: "#B3AEDB" },
};

export function Desktop(props: { display: Display; config: ShellConfig }) {
  const activeWp = () => resolveEffectiveWallpaper(prefs());
  const isPhoto = () => isPhotoWallpaper(activeWp());
  const bd = () => BACKDROPS[activeWp()] ?? BACKDROPS["deep-space"];
  const fg = () => (isPhoto() ? t.text : bd().text);
  const sub = () => (isPhoto() ? t.subtle : bd().subtle);

  let lastW = props.display.width;
  let lastH = props.display.height;
  effect(() => {
    const d = display();
    if (!d || (d.width === lastW && d.height === lastH)) return;
    lastW = d.width;
    lastH = d.height;
    Window.get(DESKTOP_WINDOW)?.setBounds({
      origin: { x: 0, y: 0 },
      size: { width: d.width, height: d.height },
    });
  });

  return (
    <Window
      id={DESKTOP_WINDOW}
      level="desktopIcon"
      frame="none"
      defaultPosition={{ x: 0, y: 0 }}
      defaultSize={{ width: props.display.width, height: props.display.height }}
      focusable={false}
      movable={false}
      resizable={false}
      minimizable={false}
      maximizable={false}
      closable={false}
      taskbar={false}
      shadow={false}
    >
      <View
        style={{
          flex: 1,
          alignItems: "center",
          justifyContent: "center",
          gap: 12,
          backgroundColor: isPhoto() ? "transparent" : bd().bg,
        }}
      >
        <If when={shouldShowDesktopTitle(prefs())}>
          <Text style={{ fontSize: t.title, fontWeight: "bold", color: fg() }}>
            {prefs().desktopTitle || props.config.desktop.title}
          </Text>
          <If when={Boolean(prefs().desktopSubtitle)}>
            <Text style={{ fontSize: t.subtitle, color: sub() }}>{prefs().desktopSubtitle}</Text>
          </If>
        </If>
      </View>
    </Window>
  );
}
