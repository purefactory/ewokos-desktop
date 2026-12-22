// Studio 3D — Pure-NSH Responsive 3D Showcase for EwokOS Desktop
// Minimal Apple Reality Composer–inspired workspace over Desk Protocol v1.1 Subsurface Swapchain.

import { host, Image, mount, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";
import { createResponsive } from "./shared/responsive";
import { createThemeStore, resolveTokens, type ThemeTokens } from "./shared/theme";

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
  accentSoft: string;
  onAccent: string;
  icon: string;
}

function studioUiFromTokens(t: ThemeTokens): StudioUi {
  return {
    isLight: t["--is-light"],
    bg: t["--bg-window"],
    bar: t["--bg-titlebar"],
    inspector: t["--bg-inspector"],
    stage: t["--bg-stage"],
    surface: t["--bg-surface"],
    control: t["--bg-control"],
    controlHover: t["--bg-control-hover"],
    hoverSubtle: t["--bg-hover"],
    hairline: t["--border-hairline"],
    text: t["--text-primary"],
    secondary: t["--text-secondary"],
    muted: t["--text-muted"],
    accent: t["--color-accent"],
    accentSoft: t["--color-accent-soft"],
    onAccent: t["--text-on-accent"],
    icon: t["--color-icon"],
  };
}

const ui = signal<StudioUi>(studioUiFromTokens(resolveTokens({})));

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

const INSPECTOR_W = 216;
const COMPACT_INSPECTOR_H = 196;
const TOP_H = 44;
const BOTTOM_H = 46;
const STAGE_PAD = 0;

function App() {
  const status = signal<Scene3dStatus>({});
  const subId = signal<string | null>(null);
  const showInspector = signal(true);
  const lastRectKey = signal("");
  let inspectorUserToggled = false;
  let initialStatusSynced = false;

  const sendCmd = async (cmd: string) => {
    const id = subId();
    if (!id) return;
    try {
      await host.call("ewok.subsurface.cmd", { id, cmd });
    } catch {}
  };

  const computeStageRect = (w: number, h: number, inspector: boolean) => {
    const compact = w < 720;
    const right = !compact && inspector ? INSPECTOR_W : 0;
    const bottomDrawer = compact && inspector ? COMPACT_INSPECTOR_H : 0;
    const x = STAGE_PAD;
    const y = TOP_H + STAGE_PAD;
    const rw = Math.max(120, Math.round(w - right - STAGE_PAD * 2));
    const rh = Math.max(100, Math.round(h - TOP_H - BOTTOM_H - bottomDrawer - STAGE_PAD * 2));
    return { x, y, w: rw, h: rh };
  };

  const syncSubsurfaceRect = (force = false) => {
    const id = subId();
    if (!id) return;
    const r = computeStageRect(vp.width(), vp.height(), showInspector());
    const key = `${r.x},${r.y},${r.w},${r.h}`;
    if (!force && key === lastRectKey()) return;
    lastRectKey.set(key);
    void sendCmd(`rect ${r.x} ${r.y} ${r.w} ${r.h} 1`);
  };

  const vp = createResponsive({
    defaultWidth: 820,
    defaultHeight: 520,
    onChange: (w) => {
      if (!inspectorUserToggled) {
        showInspector.set(w >= 720);
      }
      syncSubsurfaceRect();
    },
  });

  const attach3D = async () => {
    for (let attempt = 0; attempt < 25; attempt++) {
      try {
        const r = computeStageRect(vp.width(), vp.height(), showInspector());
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
    inspectorUserToggled = true;
    showInspector.set(!showInspector());
    syncSubsurfaceRect(true);
  };

  createThemeStore({
    syncBackdrop: true,
    onChange: (tok) => ui.set(studioUiFromTokens(tok)),
  });

  setTimeout(() => {
    void (async () => {
      await attach3D();
      syncSubsurfaceRect(true);
    })();
    setInterval(() => {
      const id = subId();
      if (!id) return;
      void (async () => {
        try {
          const st = (await host.call("ewok.subsurface.status", { id })) as Scene3dStatus;
          if (st?.ok) {
            if (!initialStatusSynced) {
              initialStatusSynced = true;
              syncSubsurfaceRect(true);
            }
            const prev = status();
            if (
              prev.fps !== st.fps ||
              prev.drawMs !== st.drawMs ||
              prev.targetFps !== st.targetFps ||
              prev.autoRotate !== st.autoRotate ||
              prev.zoom !== st.zoom ||
              prev.scene !== st.scene ||
              prev.triangles !== st.triangles ||
              prev.g2d !== st.g2d
            ) {
              status.set(st);
            }
          }
        } catch {}
      })();
    }, 200);
  }, 0);

  return (
    <View
      onLayout={vp.onLayout}
      style={{
        flex: 1,
        width: "100%",
        height: "100%",
        backgroundColor: ui().bg,
        flexDirection: vp.width() < 720 ? "column" : "row",
      }}
    >
      {/* Left / Main Responsive 3D Workspace */}
      <View style={{ flex: 1, minWidth: 0, height: "100%", flexDirection: "column" }}>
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
                <Text style={{ fontSize: 16, fontWeight: "600", color: ui().text }}>
                  {scene}
                </Text>
                <Text style={{ fontSize: 13, color: ui().secondary }}>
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
                    height: 34,
                    paddingHorizontal: 10,
                    borderRadius: 6,
                    backgroundColor: ui().control,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 13, fontWeight: "600", color: ui().text }}>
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
                  width: 34,
                  height: 32,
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

        {/* Full-Bleed Edge-to-Edge 3D Subsurface Stage */}
        <View style={{ flex: 1, backgroundColor: ui().stage }} />

        {/* Compact Apple Camera Toolbar (46px) */}
        {() => {
          const narrow = vp.width() < 520;
          const btnW = narrow ? 30 : 36;
          return (
        <View
          style={{
            height: BOTTOM_H,
            paddingHorizontal: narrow ? 10 : 16,
            backgroundColor: ui().bar,
            borderTopWidth: 1,
            borderColor: ui().hairline,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
          }}
        >
          <View style={{ flexDirection: "row", alignItems: "center", gap: narrow ? 4 : 6 }}>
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
                  width: btnW,
                  height: 34,
                  borderRadius: 6,
                  backgroundColor: ui().control,
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Text style={{ fontSize: narrow ? 13 : 15, color: ui().text }}>{b.label}</Text>
              </Button>
            ))}

            <View style={{ width: 1, height: 16, backgroundColor: ui().hairline, marginHorizontal: narrow ? 2 : 4 }} />

            <Button
              onPress={() => void adjustZoom(45)}
              hoverStyle={{ backgroundColor: ui().controlHover }}
              style={{
                width: btnW,
                height: 34,
                borderRadius: 6,
                backgroundColor: ui().control,
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: narrow ? 14 : 16, color: ui().text }}>−</Text>
            </Button>
            <Button
              onPress={() => void adjustZoom(-45)}
              hoverStyle={{ backgroundColor: ui().controlHover }}
              style={{
                width: btnW,
                height: 34,
                borderRadius: 6,
                backgroundColor: ui().control,
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: narrow ? 14 : 16, color: ui().text }}>+</Text>
            </Button>
          </View>

          {() => {
            const spinning = status().autoRotate !== false;
            return (
              <View style={{ flexDirection: "row", alignItems: "center", gap: narrow ? 4 : 8 }}>
                <Button
                  onPress={() => void toggleSpin()}
                  hoverStyle={{ backgroundColor: spinning ? ui().accent : ui().controlHover }}
                  style={{
                    height: 34,
                    paddingHorizontal: narrow ? 9 : 12,
                    borderRadius: 6,
                    backgroundColor: spinning ? ui().accent : ui().control,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: narrow ? 12 : 14, fontWeight: "600", color: spinning ? ui().onAccent : ui().text }}>
                    {spinning ? "Spin" : "Paused"}
                  </Text>
                </Button>

                <Button
                  onPress={() => void sendCmd("reset")}
                  hoverStyle={{ backgroundColor: ui().controlHover }}
                  style={{
                    height: 34,
                    paddingHorizontal: narrow ? 8 : 10,
                    borderRadius: 6,
                    backgroundColor: "transparent",
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: narrow ? 12 : 14, color: ui().secondary }}>Reset</Text>
                </Button>
              </View>
            );
          }}
        </View>
          );
        }}
      </View>

      {/* Collapsible Adaptive Inspector (Right rail on iPad/PC, Bottom drawer on compact phone) */}
      {() => {
        if (!showInspector()) return null;
        const compact = vp.width() < 720;
        const st = status();
        const curScene = st.scene ?? 0;
        const curShade = st.shade ?? 0;
        const curLight = st.light ?? 0;

        if (compact) {
          return (
            <View
              style={{
                width: "100%",
                height: COMPACT_INSPECTOR_H,
                backgroundColor: ui().inspector,
                borderTopWidth: 1,
                borderColor: ui().hairline,
                paddingHorizontal: 12,
                paddingVertical: 10,
                flexDirection: "column",
                justifyContent: "space-between",
                gap: 8,
              }}
            >
              <View style={{ flexDirection: "column", gap: 4 }}>
                <Text style={{ fontSize: 11, fontWeight: "600", color: ui().muted }}>SCENE</Text>
                <View style={{ flexDirection: "row", gap: 4 }}>
                  {SCENES.map((sc) => {
                    const active = curScene === sc.id;
                    return (
                      <Button
                        key={sc.id}
                        onPress={() => void sendCmd(`scene ${sc.id}`)}
                        style={{
                          flex: 1,
                          height: 32,
                          borderRadius: 7,
                          backgroundColor: active ? ui().accentSoft : ui().surface,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        <Text
                          numberOfLines={1}
                          style={{
                            fontSize: 11,
                            fontWeight: active ? "600" : "400",
                            color: active ? ui().accent : ui().text,
                          }}
                        >
                          {sc.label.split(" ")[0]}
                        </Text>
                      </Button>
                    );
                  })}
                </View>
              </View>

              <View style={{ flexDirection: "column", gap: 4 }}>
                <Text style={{ fontSize: 11, fontWeight: "600", color: ui().muted }}>SHADING</Text>
                <View style={{ flexDirection: "row", gap: 4 }}>
                  {SHADES.map((sh) => {
                    const active = curShade === sh.id;
                    return (
                      <Button
                        key={sh.id}
                        onPress={() => void sendCmd(`shade ${sh.id}`)}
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
                          numberOfLines={1}
                          style={{
                            fontSize: 11,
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
              </View>

              <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between", gap: 8 }}>
                <View style={{ flex: 1, flexDirection: "row", backgroundColor: ui().surface, borderRadius: 8, padding: 2, gap: 2 }}>
                  {LIGHTS.map((lt) => {
                    const active = curLight === lt.id;
                    return (
                      <Button
                        key={lt.id}
                        onPress={() => void sendCmd(`light ${lt.id}`)}
                        style={{
                          flex: 1,
                          height: 28,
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
                <Text style={{ fontSize: 11, color: ui().muted }}>
                  {`${st.g2d ? "G2D" : "CPU"} · ${st.triangles ?? 0} tris`}
                </Text>
              </View>
            </View>
          );
        }

        return (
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
            <View style={{ flexDirection: "column", gap: 18 }}>
                  {/* Scene Picker */}
                  <View style={{ flexDirection: "column", gap: 4 }}>
                    <Text style={{ fontSize: 13, fontWeight: "600", color: ui().muted, paddingHorizontal: 8, marginBottom: 4 }}>
                      SCENE
                    </Text>
                    {SCENES.map((sc) => {
                      const active = curScene === sc.id;
                      return (
                        <Button
                          key={sc.id}
                          onPress={() => void sendCmd(`scene ${sc.id}`)}
                          hoverStyle={{ backgroundColor: active ? ui().accentSoft : ui().hoverSubtle }}
                          style={{
                            height: 40,
                            paddingHorizontal: 10,
                            borderRadius: 7,
                            backgroundColor: active ? ui().accentSoft : "transparent",
                            alignItems: "flex-start",
                            justifyContent: "center",
                          }}
                        >
                          <Text
                            style={{
                              fontSize: 15,
                              fontWeight: active ? "600" : "400",
                              color: active ? ui().accent : ui().text,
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
                    <Text style={{ fontSize: 13, fontWeight: "600", color: ui().muted, paddingHorizontal: 8 }}>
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
                                  height: 36,
                                  borderRadius: 7,
                                  backgroundColor: active ? ui().control : ui().surface,
                                  alignItems: "center",
                                  justifyContent: "center",
                                }}
                              >
                                <Text
                                  style={{
                                    fontSize: 14,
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
                    <Text style={{ fontSize: 13, fontWeight: "600", color: ui().muted, paddingHorizontal: 8 }}>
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
                              height: 34,
                              borderRadius: 6,
                              backgroundColor: active ? ui().control : "transparent",
                              alignItems: "center",
                              justifyContent: "center",
                            }}
                          >
                            <Text
                              style={{
                                fontSize: 13,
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

            {/* Quiet Single-Line Hardware Footer */}
            <Text style={{ fontSize: 13, color: ui().muted, paddingHorizontal: 6 }}>
              {`Desk v1.3 · ${st.g2d ? "G2D" : "CPU"} · ${st.triangles ?? 0} tris`}
            </Text>
          </View>
        );
      }}
    </View>
  );
}

mount(() => (
  <Window id="main" transparent defaultSize={{ width: 820, height: 520 }}>
    {App}
  </Window>
));
