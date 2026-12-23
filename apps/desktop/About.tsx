// "About EwokOS": centered macOS-style system information dialog.

import { cleanup, effect, Image, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { GLYPHS, GLYPHS_DARK, GLYPHS_GREEN } from "./icons";
import { isShellAppId } from "./MenuBar";
import { display, prefs, setWindowBackdrop, tokens, windows } from "./system";
import { themeDisplayName } from "./theme";

export function About(props: { open: boolean; onOpenChange: (open: boolean) => void }) {
  const tok = () => tokens();

  const syncBackdrop = () => {
    if (!props.open) return;
    const t = tok();
    void setWindowBackdrop("about", {
      style: t["--backdrop-style"],
      radius: t["--backdrop-radius"],
      tint: t["--backdrop-tint"],
      cornerRadius: t["--win-radius"],
    });
  };
  let openTimer: ReturnType<typeof setTimeout> | null = null;
  effect(() => {
    const t = tok();
    if (!props.open) return;
    void setWindowBackdrop("about", {
      style: t["--backdrop-style"],
      radius: t["--backdrop-radius"],
      tint: t["--backdrop-tint"],
      cornerRadius: t["--win-radius"],
    });
    if (openTimer) clearTimeout(openTimer);
    openTimer = setTimeout(syncBackdrop, 25);
  });
  cleanup(() => {
    if (openTimer) clearTimeout(openTimer);
  });

  const row = (label: string, value: () => string, last = false) => (
    <View
      style={{
        flexDirection: "row",
        alignItems: "center",
        paddingVertical: 7,
        gap: 14,
        borderBottomWidth: last ? 0 : 1,
        borderBottomColor: tok()["--border-hairline"],
      }}
    >
      <Text
        numberOfLines={1}
        style={{ width: 112, fontSize: 12, color: tok()["--text-secondary"], textAlign: "right" }}
      >
        {label}
      </Text>
      <Text numberOfLines={1} style={{ flex: 1, fontSize: 12, color: tok()["--text-primary"] }}>
        {value()}
      </Text>
    </View>
  );

  const screen = () => {
    const d = display();
    if (d === null) return "—";
    const pw = d.physicalWidth ?? d.width;
    const ph = d.physicalHeight ?? d.height;
    const sc = d.scale ?? 1;
    return sc !== 1
      ? `${pw} × ${ph} · ${d.width} × ${d.height} pt @${sc}x`
      : `${d.width} × ${d.height} px`;
  };

  const safeArea = () => {
    const d = display();
    if (d === null) return "—";
    return `${d.safe.width} × ${d.safe.height} pt`;
  };

  const windowStats = () => {
    const apps = windows().filter((w) => !isShellAppId(w.app)).length;
    return apps === 0 ? "Desktop Shell active" : `${apps} running app${apps === 1 ? "" : "s"}`;
  };

  const appearanceLabel = () => `${themeDisplayName(prefs().theme)} · Sarasa Mono SC`;

  return (
    <Window
      id="about"
      kind="dialog"
      title="About EwokOS"
      open={props.open}
      onOpenChange={({ open }: { open: boolean }) => props.onOpenChange(open)}
      defaultSize={{ width: 480, height: 420 }}
      defaultPosition="center"
      transparent
      resizable={false}
      minimizable={false}
      maximizable={false}
      closeOnEscape
    >
      <If when={props.open}>
      <View
        style={{
          flex: 1,
          paddingHorizontal: 24,
          paddingTop: 18,
          paddingBottom: 14,
          backgroundColor: tok()["--bg-window"],
          flexDirection: "column",
        }}
      >
        {/* Hero emblem & product title */}
        <View style={{ alignItems: "center", gap: 4, paddingBottom: 14 }}>
          <View
            style={{
              width: 52,
              height: 52,
              borderRadius: 13,
              alignItems: "center",
              justifyContent: "center",
              backgroundColor: tok()["--bg-surface"],
              borderWidth: 1,
              borderColor: tok()["--border-control"],
            }}
          >
            <Image
              src={tok()["--is-pixel"] ? GLYPHS_GREEN.ewok : tok()["--is-light"] ? GLYPHS_DARK.ewok : GLYPHS.ewok}
              style={{ width: 34, height: 34 }}
            />
          </View>
          <Text style={{ fontSize: 19, fontWeight: "bold", color: tok()["--text-primary"], marginTop: 4 }}>
            EwokOS
          </Text>
          <Text style={{ fontSize: 12, color: tok()["--text-secondary"] }}>
            Desktop Environment · Version 1.2 (AArch64)
          </Text>
        </View>

        {/* Grouped specification card */}
        <View
          style={{
            paddingHorizontal: 14,
            paddingVertical: 2,
            borderRadius: 10,
            backgroundColor: tok()["--bg-card"],
            borderWidth: 1,
            borderColor: tok()["--border-hairline"],
          }}
        >
          {row("Operating System", () => "EwokOS Microkernel (POSIX-like)")}
          {row("Architecture", () => "ARM64 / AArch64 (QEMU virt)")}
          {row("Compositor", () => "deskd · Desk Protocol v1.2")}
          {row("UI Runtime", () => "NSH Runtime · Direct /dev/desk")}
          {row("Display", screen)}
          {row("Safe Area", safeArea)}
          {row("Windows", windowStats)}
          {row("Appearance", appearanceLabel, true)}
        </View>

        {/* Flexible breathing room + balanced footer */}
        <View style={{ flex: 1 }} />
        <View style={{ alignItems: "center", paddingTop: 10 }}>
          <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>
            © 2026 EwokOS Desktop Project · Open Source
          </Text>
        </View>
      </View>
      </If>
    </Window>
  );
}
