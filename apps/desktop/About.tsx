// "About EwokOS": centered macOS-style system information dialog.

import { Image, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { GLYPHS } from "./icons";
import { SHELL_APP_ID } from "./MenuBar";
import { display, windows } from "./system";

export function About(props: { open: boolean; onOpenChange: (open: boolean) => void }) {
  const row = (label: string, value: () => string, divider = true) => (
    <View>
      <View
        style={{
          flexDirection: "row",
          alignItems: "center",
          paddingVertical: 5,
          gap: 14,
        }}
      >
        <Text style={{ width: 136, fontSize: 13, color: "#9BA4B8", textAlign: "right" }}>{label}</Text>
        <Text style={{ flex: 1, fontSize: 13, color: "#F2F4F8" }}>{value()}</Text>
      </View>
      {divider ? <View style={{ height: 1, backgroundColor: "#FFFFFF0E" }} /> : null}
    </View>
  );

  const screen = () => {
    const d = display();
    if (d === null) return "—";
    const shape =
      d.shape === "round" ? "Round" : d.shape === "rounded_rect" ? "Rounded" : "Standard";
    return `${d.width} × ${d.height} px (${shape})`;
  };

  const safeArea = () => {
    const d = display();
    if (d === null) return "—";
    return `${d.safe.width} × ${d.safe.height} px`;
  };

  const windowStats = () => {
    const apps = windows().filter((w) => w.app !== SHELL_APP_ID).length;
    return apps === 0 ? "Desktop Shell active" : `${apps} running app${apps === 1 ? "" : "s"}`;
  };

  return (
    <Window
      id="about"
      kind="dialog"
      title="EwokOS"
      open={props.open}
      onOpenChange={({ open }: { open: boolean }) => props.onOpenChange(open)}
      defaultSize={{ width: 500, height: 516 }}
      defaultPosition="center"
      resizable={false}
      minimizable={false}
      maximizable={false}
      closeOnEscape
    >
      <View
        style={{
          flex: 1,
          paddingHorizontal: 32,
          paddingTop: 26,
          paddingBottom: 30,
          backgroundColor: "#1B1D23",
        }}
      >
        {/* Hero emblem & product title */}
        <View style={{ alignItems: "center", gap: 6, paddingBottom: 16 }}>
          <View
            style={{
              width: 64,
              height: 64,
              borderRadius: 16,
              alignItems: "center",
              justifyContent: "center",
              backgroundColor: "#262A35",
              borderWidth: 1,
              borderColor: "#FFFFFF24",
            }}
          >
            <Image src={GLYPHS.ewok} style={{ width: 42, height: 42 }} />
          </View>
          <Text style={{ fontSize: 22, fontWeight: "bold", color: "#FFFFFF", marginTop: 4 }}>EwokOS</Text>
          <Text style={{ fontSize: 13, color: "#9AA4B8" }}>
            Desktop Environment · Version 1.1 (AArch64)
          </Text>
        </View>

        {/* Grouped specification card */}
        <View
          style={{
            paddingHorizontal: 18,
            paddingVertical: 6,
            borderRadius: 12,
            backgroundColor: "#23262F",
            borderWidth: 1,
            borderColor: "#FFFFFF16",
          }}
        >
          {row("Operating System", () => "EwokOS Microkernel (POSIX-like)")}
          {row("Architecture", () => "ARM64 / AArch64 (QEMU virt)")}
          {row("Compositor", () => "deskd · Desk Protocol v1.1")}
          {row("UI Runtime", () => "NSH Runtime · Direct /dev/desk")}
          {row("Display", screen)}
          {row("Safe Area", safeArea)}
          {row("Windows", windowStats)}
          {row("Appearance", () => "EwokOS Dark · Sarasa Mono SC", false)}
        </View>

        {/* Flexible breathing room + balanced footer */}
        <View style={{ flex: 1 }} />
        <View style={{ alignItems: "center", paddingTop: 14 }}>
          <Text style={{ fontSize: 12, color: "#FFFFFF58" }}>
            © 2026 EwokOS Desktop Project · Open Source
          </Text>
        </View>
      </View>
    </Window>
  );
}
