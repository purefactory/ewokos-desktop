// Studio 3D — Pure-NSH Responsive 3D Showcase for EwokOS Desktop
// Minimal Apple Reality Composer–inspired workspace over Desk Protocol v1.1 Subsurface Swapchain.

import { host, Image, mount, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";

const INSPECTOR_ICON = `data:image/svg+xml,${encodeURIComponent(
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none">` +
    `<rect x="3" y="4.5" width="18" height="15" rx="2.5" stroke="#c8c8d0" stroke-width="1.7"/>` +
    `<line x1="15" y1="4.5" x2="15" y2="19.5" stroke="#c8c8d0" stroke-width="1.6"/>` +
    `<line x1="16.8" y1="8.8" x2="18.8" y2="8.8" stroke="#c8c8d0" stroke-width="1.5" stroke-linecap="round"/>` +
    `<line x1="16.8" y1="12" x2="18.8" y2="12" stroke="#c8c8d0" stroke-width="1.5" stroke-linecap="round"/>` +
    `</svg>`,
)}`;

interface StudioUi {
  isLight: boolean;
  bg: string;
  bar: string;
  inspector: string;
  stage: string;
  surface: string;
  control: string;
  controlHover: string;
  hoverSubtle: string;
  hairline: string;
  text: string;
  secondary: string;
  muted: string;
  accent: string;
  icon: string;
}

function buildStudioUi(theme: string, accent?: string): StudioUi {
  const acc = accent && /^#[0-9a-fA-F]{6}$/.test(accent)
    ? accent
    : theme === "apple-light"
      ? "#007aff"
      : theme === "midnight-ocean"
        ? "#38bdf8"
        : theme === "emerald-noir"
          ? "#34d399"
          : "#0a84ff";
  if (theme === "apple-light") {
    return {
      isLight: true,
      bg: "#f5f6f9",
      bar: "#f5f6f9",
      inspector: "#f0f2f6",
      stage: "#0d0f15",
      surface: "#e6e8ef",
      control: "#ffffff",
      controlHover: "#e2e5ed",
      hoverSubtle: "#0000000c",
      hairline: "#d8dce3",
      text: "#1d1d1f",
      secondary: "#515154",
      muted: "#7c7c82",
      accent: acc,
      icon: "#3a3a3c",
    };
  }
  if (theme === "midnight-ocean") {
    return {
      isLight: false,
      bg: "#0e1526",
      bar: "#131d33",
      inspector: "#111b2e",
      stage: "#080d1a",
      surface: "#1a2742",
      control: "#243557",
      controlHover: "#304670",
      hoverSubtle: "#ffffff0d",
      hairline: "#223352",
      text: "#f0f7ff",
      secondary: "#9bb3d4",
      muted: "#6982a6",
      accent: acc,
      icon: "#d1dceb",
    };
  }
  if (theme === "emerald-noir") {
    return {
      isLight: false,
      bg: "#0c1614",
      bar: "#111f1c",
      inspector: "#0f1c19",
      stage: "#07100e",
      surface: "#172b26",
      control: "#203933",
      controlHover: "#2a4a42",
      hoverSubtle: "#ffffff0d",
      hairline: "#1f3630",
      text: "#ecfdf5",
      secondary: "#9abfb3",
      muted: "#678c80",
      accent: acc,
      icon: "#cde3db",
    };
  }
  return {
    isLight: false,
    bg: "#121316",
    bar: "#18191d",
    inspector: "#1c1d21",
    stage: "#0d0f15",
    surface: "#23252b",
    control: "#2c2e36",
    controlHover: "#393c46",
    hoverSubtle: "#ffffff0d",
    hairline: "#292b32",
    text: "#f5f5f7",
    secondary: "#989aa3",
    muted: "#64666f",
    accent: acc,
    icon: "#c8c8d0",
  };
}

const ui = signal<StudioUi>(buildStudioUi("macos-dark"));

interface Scene3dStatus {
  ok?: boolean;
  scene?: number;
  shade?: number;
  light?: number;
  autoRotate?: boolean;
  zoom?: number;
  fps?: number;
  targetFps?: number;
  drawMs?: number;
  triangles?: number;
  vertices?: number;
  g2d?: boolean;
  pgl3d?: boolean;
}

const SCENES = [
  { id: 0, label: "Torus Knot" },
  { id: 1, label: "Solar Orrery" },
  { id: 2, label: "Crystal Core" },
  { id: 3, label: "Wave Field" },
] as const;

const SHADES = [
  { id: 0, label: "Solid" },
  { id: 1, label: "Wireframe" },
  { id: 2, label: "Normals" },
  { id: 3, label: "Hologram" },
] as const;

const LIGHTS = [
  { id: 0, label: "Cyan" },
  { id: 1, label: "Neon" },
  { id: 2, label: "Emerald" },
] as const;

const INSPECTOR_W = 232;
const TOP_H = 44;
const BOTTOM_H = 50;
const STAGE_PAD = 12;

function App() {
  const status = signal<Scene3dStatus>({});
  const subId = signal<string | null>(null);
  const showInspector = signal(true);
  const winSize = signal({ w: 980, h: 620 });
  const lastRectKey = signal("");

  const sendCmd = async (cmd: string) => {
    const id = subId();
    if (!id) return;
    try {
      await host.call("ewok.subsurface.cmd", { id, cmd });
    } catch {}
  };

  const computeStageRect = (w: number, h: number, inspector: boolean) => {
    const right = inspector ? INSPECTOR_W : 0;
    const x = Math.round(STAGE_PAD + 1);
    const y = Math.round(TOP_H + STAGE_PAD + 1);
    const rw = Math.max(160, Math.round(w - right - STAGE_PAD * 2 - 2));
    const rh = Math.max(120, Math.round(h - TOP_H - BOTTOM_H - STAGE_PAD * 2 - 2));
    return { x, y, w: rw, h: rh };
  };

  const syncSubsurfaceRect = () => {
    const id = subId();
    if (!id) return;
    const sz = winSize();
    const r = computeStageRect(sz.w, sz.h, showInspector());
    const key = `${r.x},${r.y},${r.w},${r.h}`;
    if (key === lastRectKey()) return;
    lastRectKey.set(key);
    void sendCmd(`rect ${r.x} ${r.y} ${r.w} ${r.h} 1`);
  };

  const attach3D = async () => {
    for (let attempt = 0; attempt < 25; attempt++) {
      try {
        const sz = winSize();
        const r = computeStageRect(sz.w, sz.h, showInspector());
        const att = (await host.call("ewok.subsurface.attach", {
          kind: "scene3d",
          x: r.x,
          y: r.y,
          width: r.w,
          height: r.h,
        })) as { ok?: boolean; id?: string };
        if (att?.ok && att.id) {
          subId.set(att.id);
          lastRectKey.set(`${r.x},${r.y},${r.w},${r.h}`);
          return;
        }
      } catch {}
      await new Promise((res) => setTimeout(res, 100));
    }
  };

  const orbit = async (dyaw: number, dpitch: number) => {
    await sendCmd(`orbit ${dyaw} ${dpitch}`);
  };

  const adjustZoom = async (delta: number) => {
    const cur = status().zoom ?? 420;
    const next = Math.max(220, Math.min(760, cur + delta));
    await sendCmd(`zoom ${next}`);
  };

  const toggleSpin = async () => {
    await sendCmd(`auto ${status().autoRotate === false ? 1 : 0}`);
  };

  const cycleRefresh = async () => {
    const cur = status().targetFps ?? 120;
    const next = cur === 60 ? 120 : cur === 120 ? 0 : 60;
    await sendCmd(`fps ${next}`);
  };

  const toggleInspector = () => {
    showInspector.set(!showInspector());
    syncSubsurfaceRect();
  };

  const loadTheme = async () => {
    try {
      const [th, sh] = await Promise.all([
        host.call("ewok.fs.read", { path: "/etc/desk/theme.json" }).catch(() => null),
        host.call("ewok.fs.read", { path: "/etc/desk/shell.json" }).catch(() => null),
      ]);
      const thJson = (th as any)?.text ? JSON.parse((th as any).text) : null;
      const shJson = (sh as any)?.text ? JSON.parse((sh as any).text) : null;
      if (thJson?.theme || shJson?.accent) {
        ui.set(buildStudioUi(thJson?.theme ?? "macos-dark", shJson?.accent));
      }
    } catch {}
  };

  setTimeout(() => {
    let curTheme = "macos-dark";
    let curAccent: string | undefined;
    host.on("ewok.settings.changed", (ev: any) => {
      if (ev && typeof ev === "object") {
        if (typeof ev.theme === "string") curTheme = ev.theme;
        if (typeof ev.accent === "string") curAccent = ev.accent;
        ui.set(buildStudioUi(curTheme, curAccent));
      }
    });
    void (async () => {
      await loadTheme();
      await attach3D();
      syncSubsurfaceRect();
    })();
    setInterval(() => {
      const id = subId();
      if (!id) return;
      void (async () => {
        try {
          const st = (await host.call("ewok.subsurface.status", { id })) as Scene3dStatus;
          if (st?.ok) status.set(st);
        } catch {}
      })();
    }, 200);
  }, 0);

  return (
    <View
      onLayout={(e: { bounds: { size: { width: number; height: number } } }) => {
        const w = Math.round(e.bounds.size.width);
        const h = Math.round(e.bounds.size.height);
        if (w > 100 && h > 100) {
          const prev = winSize();
          if (prev.w !== w || prev.h !== h) {
            winSize.set({ w, h });
            syncSubsurfaceRect();
          }
        }
      }}
      style={{
        flex: 1,
        width: "100%",
        height: "100%",
        backgroundColor: ui().bg,
        flexDirection: "row",
      }}
    >
      {/* Left Responsive 3D Workspace */}
      <View style={{ flex: 1, height: "100%", flexDirection: "column" }}>
        {/* Minimal Header Bar (44px) */}
        <View
          style={{
            height: TOP_H,
            paddingHorizontal: 14,
            backgroundColor: ui().bar,
            borderBottomWidth: 1,
            borderColor: ui().hairline,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
          }}
        >
          {() => {
            const st = status();
            const scene = SCENES[st.scene ?? 0]?.label ?? "Torus Knot";
            return (
              <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
                <Text style={{ fontSize: 14, fontWeight: "600", color: ui().text }}>
                  {scene}
                </Text>
                <Text style={{ fontSize: 11, color: ui().secondary }}>
                  {`${st.fps ?? 0} fps · ${st.drawMs ?? 0} ms`}
                </Text>
              </View>
            );
          }}

          <View style={{ flexDirection: "row", alignItems: "center", gap: 8 }}>
            {() => {
              const target = status().targetFps ?? 120;
              return (
                <Button
                  onPress={() => void cycleRefresh()}
                  hoverStyle={{ backgroundColor: ui().controlHover }}
                  style={{
                    height: 26,
                    paddingHorizontal: 10,
                    borderRadius: 6,
                    backgroundColor: ui().control,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 11, fontWeight: "600", color: ui().text }}>
                    {target === 0 ? "MAX" : `${target} Hz`}
                  </Text>
                </Button>
              );
            }}

            {() => (
              <Button
                onPress={toggleInspector}
                hoverStyle={{ backgroundColor: ui().controlHover }}
                style={{
                  width: 28,
                  height: 26,
                  borderRadius: 6,
                  backgroundColor: showInspector() ? ui().control : "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image src={INSPECTOR_ICON} style={{ width: 15, height: 15, tintColor: ui().icon }} />
              </Button>
            )}
          </View>
        </View>

        {/* Full-Bleed Responsive 3D Subsurface Frame */}
        <View style={{ flex: 1, padding: STAGE_PAD }}>
          <View
            style={{
              flex: 1,
              borderRadius: 12,
              backgroundColor: ui().stage,
              borderWidth: 1,
              borderColor: ui().hairline,
            }}
          />
        </View>

        {/* Compact Apple Camera Toolbar (50px) */}
        <View
          style={{
            height: BOTTOM_H,
            paddingHorizontal: 16,
            backgroundColor: ui().bar,
            borderTopWidth: 1,
            borderColor: ui().hairline,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
          }}
        >
          <View style={{ flexDirection: "row", alignItems: "center", gap: 6 }}>
            {[
              { label: "←", dyaw: -28, dpitch: 0 },
              { label: "→", dyaw: 28, dpitch: 0 },
              { label: "↑", dyaw: 0, dpitch: -18 },
              { label: "↓", dyaw: 0, dpitch: 18 },
            ].map((b) => (
              <Button
                key={b.label}
                onPress={() => void orbit(b.dyaw, b.dpitch)}
                hoverStyle={{ backgroundColor: ui().controlHover }}
                style={{
                  width: 30,
                  height: 28,
                  borderRadius: 6,
                  backgroundColor: ui().control,
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Text style={{ fontSize: 13, color: ui().text }}>{b.label}</Text>
              </Button>
            ))}

            <View style={{ width: 1, height: 16, backgroundColor: ui().hairline, marginHorizontal: 4 }} />

            <Button
              onPress={() => void adjustZoom(45)}
              hoverStyle={{ backgroundColor: ui().controlHover }}
              style={{
                width: 30,
                height: 28,
                borderRadius: 6,
                backgroundColor: ui().control,
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: 14, color: ui().text }}>−</Text>
            </Button>
            <Button
              onPress={() => void adjustZoom(-45)}
              hoverStyle={{ backgroundColor: ui().controlHover }}
              style={{
                width: 30,
                height: 28,
                borderRadius: 6,
                backgroundColor: ui().control,
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: 14, color: ui().text }}>+</Text>
            </Button>
          </View>

          {() => {
            const spinning = status().autoRotate !== false;
            return (
              <View style={{ flexDirection: "row", alignItems: "center", gap: 8 }}>
                <Button
                  onPress={() => void toggleSpin()}
                  hoverStyle={{ backgroundColor: spinning ? "#1e90ff" : ui().controlHover }}
                  style={{
                    height: 28,
                    paddingHorizontal: 12,
                    borderRadius: 6,
                    backgroundColor: spinning ? ui().accent : ui().control,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 12, fontWeight: "500", color: "#ffffff" }}>
                    {spinning ? "Spin" : "Paused"}
                  </Text>
                </Button>

                <Button
                  onPress={() => void sendCmd("reset")}
                  hoverStyle={{ backgroundColor: ui().controlHover }}
                  style={{
                    height: 28,
                    paddingHorizontal: 10,
                    borderRadius: 6,
                    backgroundColor: "transparent",
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 12, color: ui().secondary }}>Reset</Text>
                </Button>
              </View>
            );
          }}
        </View>
      </View>

      {/* Collapsible Minimal Right Inspector */}
      {() =>
        showInspector() ? (
          <View
            style={{
              width: INSPECTOR_W,
              height: "100%",
              backgroundColor: ui().inspector,
              borderLeftWidth: 1,
              borderColor: ui().hairline,
              padding: 14,
              flexDirection: "column",
              justifyContent: "space-between",
            }}
          >
            {() => {
              const st = status();
              const curScene = st.scene ?? 0;
              const curShade = st.shade ?? 0;
              const curLight = st.light ?? 0;

              return (
                <View style={{ flexDirection: "column", gap: 18 }}>
                  {/* Scene Picker */}
                  <View style={{ flexDirection: "column", gap: 4 }}>
                    <Text style={{ fontSize: 11, fontWeight: "600", color: ui().muted, paddingHorizontal: 8, marginBottom: 4 }}>
                      SCENE
                    </Text>
                    {SCENES.map((sc) => {
                      const active = curScene === sc.id;
                      return (
                        <Button
                          key={sc.id}
                          onPress={() => void sendCmd(`scene ${sc.id}`)}
                          hoverStyle={{ backgroundColor: active ? "#0a84ff33" : "#ffffff0d" }}
                          style={{
                            height: 32,
                            paddingHorizontal: 10,
                            borderRadius: 7,
                            backgroundColor: active ? "#0a84ff26" : "transparent",
                            alignItems: "flex-start",
                            justifyContent: "center",
                          }}
                        >
                          <Text
                            style={{
                              fontSize: 13,
                              fontWeight: active ? "600" : "400",
                              color: active ? "#5eb0ff" : ui().text,
                            }}
                          >
                            {sc.label}
                          </Text>
                        </Button>
                      );
                    })}
                  </View>

                  {/* Shading Segmented Grid */}
                  <View style={{ flexDirection: "column", gap: 6 }}>
                    <Text style={{ fontSize: 11, fontWeight: "600", color: ui().muted, paddingHorizontal: 8 }}>
                      SHADING
                    </Text>
                    <View style={{ flexDirection: "column", gap: 4 }}>
                      {[
                        [SHADES[0], SHADES[1]],
                        [SHADES[2], SHADES[3]],
                      ].map((pair, rIdx) => (
                        <View key={rIdx} style={{ flexDirection: "row", gap: 4 }}>
                          {pair.map((sh) => {
                            const active = curShade === sh.id;
                            return (
                              <Button
                                key={sh.id}
                                onPress={() => void sendCmd(`shade ${sh.id}`)}
                                hoverStyle={{ backgroundColor: active ? ui().controlHover : "#ffffff0d" }}
                                style={{
                                  flex: 1,
                                  height: 30,
                                  borderRadius: 7,
                                  backgroundColor: active ? ui().control : ui().surface,
                                  alignItems: "center",
                                  justifyContent: "center",
                                }}
                              >
                                <Text
                                  style={{
                                    fontSize: 12,
                                    fontWeight: active ? "600" : "400",
                                    color: active ? ui().text : ui().secondary,
                                  }}
                                >
                                  {sh.label}
                                </Text>
                              </Button>
                            );
                          })}
                        </View>
                      ))}
                    </View>
                  </View>

                  {/* Lighting Segmented Bar */}
                  <View style={{ flexDirection: "column", gap: 6 }}>
                    <Text style={{ fontSize: 11, fontWeight: "600", color: ui().muted, paddingHorizontal: 8 }}>
                      LIGHTING
                    </Text>
                    <View
                      style={{
                        flexDirection: "row",
                        backgroundColor: ui().surface,
                        borderRadius: 8,
                        padding: 2,
                        gap: 2,
                      }}
                    >
                      {LIGHTS.map((lt) => {
                        const active = curLight === lt.id;
                        return (
                          <Button
                            key={lt.id}
                            onPress={() => void sendCmd(`light ${lt.id}`)}
                            hoverStyle={{ backgroundColor: active ? ui().controlHover : "#ffffff0a" }}
                            style={{
                              flex: 1,
                              height: 26,
                              borderRadius: 6,
                              backgroundColor: active ? ui().control : "transparent",
                              alignItems: "center",
                              justifyContent: "center",
                            }}
                          >
                            <Text
                              style={{
                                fontSize: 11,
                                fontWeight: active ? "600" : "400",
                                color: active ? ui().text : ui().secondary,
                              }}
                            >
                              {lt.label}
                            </Text>
                          </Button>
                        );
                      })}
                    </View>
                  </View>
                </View>
              );
            }}

            {/* Quiet Single-Line Hardware Footer */}
            {() => {
              const st = status();
              return (
                <Text style={{ fontSize: 11, color: ui().muted, paddingHorizontal: 6 }}>
                  {`Desk v1.1 · ${st.g2d ? "G2D" : "CPU"} · ${st.triangles ?? 0} tris`}
                </Text>
              );
            }}
          </View>
        ) : null
      }
    </View>
  );
}

mount(() => (
  <Window id="main" defaultSize={{ width: 980, height: 620 }}>
    {App}
  </Window>
));
