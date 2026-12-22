// Prism — Desk Protocol v1.2 Spatial Frosted-Glass Compositor Studio
//
// Showcases six compositor-native superpowers that legacy xserverd cannot do:
//   1. Real-time compositor backdrop blur / acrylic glass (WIN_SET_BACKDROP)
//   2. 120fps spring & cubic visual transforms + desktop-wide Mission Control
//      Expose across BOTH NSH and X11 apps with zero client re-layout (WIN_SET_TRANSFORM)
//   3. Zero-copy live desktop & per-window capture mirror (CAPTURE_FRAME)
//   4. Non-rectangular click-through portal cutout (WIN_SET_REGIONS)
//   5. Embedded independent 120fps double-buffered 3D swapchain (SUBSURFACE)
//   6. Borderless CSD interactive move/resize & live cursor lab

import { host, mount, Scroll, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";
import { createResponsive } from "./shared/responsive";
import { createThemeStore, GLASS_TINTS, WIN_METRICS } from "./shared/theme";

interface WmWin {
  id: number;
  title: string;
  app: string;
  state: string;
  focused: boolean;
  mapped: boolean;
  x: number;
  y: number;
  w: number;
  h: number;
  type: number;
}

interface GpuCaps {
  deskVersion?: string;
  g2dAvailable?: boolean;
  backdropBlurSupported?: boolean;
  transformSupported?: boolean;
  regionsSupported?: boolean;
  captureSupported?: boolean;
  subsurfaceSupported?: boolean;
  swapchainSupported?: boolean;
}

interface Scene3dStatus {
  ok?: boolean;
  fps?: number;
  drawMs?: number;
  triangles?: number;
  scene?: number;
  g2d?: boolean;
}

type StageMode = "mirror" | "sub3d" | "portal";
type BackdropStyle = "acrylic" | "blur" | "none";

const TOP_H = 44;
const SIDE_W = 240;
const DECK_H = 92;
const STAGE_PAD = 10;
const CORNER_R = WIN_METRICS["--win-radius"];

const TINTS = GLASS_TINTS;

const CURSORS = [
  { id: "default", label: "Arrow" },
  { id: "hand", label: "Hand" },
  { id: "crosshair", label: "Cross" },
  { id: "text", label: "Text" },
  { id: "wait", label: "Wait" },
  { id: "move", label: "Move" },
];

const SCENES_3D = [
  { id: 0, label: "Torus" },
  { id: 1, label: "Cube" },
  { id: 2, label: "Crystal" },
  { id: 3, label: "Galaxy" },
];

function isXApp(w: WmWin): boolean {
  const a = (w.app || "").toLowerCase();
  return a === "xdeskd" || a.startsWith("x11") || a.startsWith("xwin") || a === "";
}

let onEscapeExpose: (() => void) | null = null;

function App() {
  const showControls = signal(true);
  let controlsUserToggled = false;
  const dispSize = signal({ w: 1376, h: 1032 });
  const selfWinId = signal(0);
  const caps = signal<GpuCaps>({});
  const wins = signal<WmWin[]>([]);

  const stageMode = signal<StageMode>("mirror");
  const mirrorTarget = signal(0); // 0 = full desktop, >0 = specific win_id

  const backdropStyle = signal<BackdropStyle>("none");
  const blurRadius = signal(18);
  const tintIdx = signal(0);
  const opacityPct = signal(100);
  const activeCursor = signal("default");
  const exposeActive = signal(false);
  const statusBanner = signal("Live Mirror Ready");

  const sub3dId = signal<string | null>(null);
  const sub3dStatus = signal<Scene3dStatus>({});
  const sceneIdx = signal(0);

  const vp = createResponsive({
    defaultWidth: 840,
    defaultHeight: 530,
    onChange: (w) => {
      if (!controlsUserToggled) {
        showControls.set(w >= 760);
      }
      void applyRegions();
      void syncCapturePreview();
      if (stageMode() === "sub3d") void attach3d();
    },
  });

  const themeStore = createThemeStore({
    syncBackdrop: false,
    onChange: (tok, pref) => {
      if (tok["--is-glass"]) {
        backdropStyle.set(pref.glassStyle);
        blurRadius.set(pref.glassRadius);
        const idx = TINTS.findIndex((t) => t.id === pref.glassTint);
        if (idx >= 0) tintIdx.set(idx);
      } else {
        backdropStyle.set("none");
        blurRadius.set(0);
      }
      void applyBackdrop();
    },
  });

  let exposeIds: number[] = [];

  function stageRect() {
    const w = vp.width();
    const h = vp.height();
    const compact = w < 760;
    const left = !compact && showControls() ? SIDE_W : 0;
    const visible = !(compact && showControls());
    const x = left + STAGE_PAD;
    const y = TOP_H + STAGE_PAD;
    const rw = Math.max(120, w - left - STAGE_PAD * 2);
    const rh = Math.max(120, h - TOP_H - DECK_H - STAGE_PAD * 2);
    return { x, y, w: rw, h: rh, visible };
  }

  function toggleControls() {
    controlsUserToggled = true;
    showControls.set(!showControls());
    void applyRegions();
    void syncCapturePreview();
    if (stageMode() === "sub3d") void attach3d();
  }

  async function applyBackdrop() {
    const mode = stageMode();
    if (mode === "portal") {
      // Crystal-clear cutout in Portal mode so the underlying window is razor sharp
      await host.call("ewok.window.setBackdrop", {
        style: "none",
        radius: 0,
        tint: 0,
        cornerRadius: CORNER_R,
      }).catch(() => {});
      return;
    }
    const tint = TINTS[tintIdx()] ?? TINTS[0];
    await host.call("ewok.window.setBackdrop", {
      style: backdropStyle(),
      radius: blurRadius(),
      tint: tint.argb,
      cornerRadius: CORNER_R,
    }).catch(() => {});
  }

  async function applyRegions() {
    const sw = vp.width();
    const sh = vp.height();
    const sideW = sw >= 760 && showControls() ? SIDE_W : 0;
    if (stageMode() === "portal" && !(sw < 760 && showControls())) {
      // Only top toolbar, left rail (when visible), and bottom deck accept pointer events;
      // the center stage becomes a TRUE click-through portal to windows underneath!
      const rects = [{ x: 0, y: 0, w: sw, h: TOP_H }];
      if (sideW > 0) rects.push({ x: 0, y: TOP_H, w: sideW, h: Math.max(1, sh - TOP_H) });
      rects.push({ x: sideW, y: Math.max(TOP_H, sh - DECK_H), w: Math.max(1, sw - sideW), h: DECK_H });
      await host.call("ewok.window.setRegions", { input: rects }).catch(() => {});
    } else {
      // Empty input list resets to full window hit-testing
      await host.call("ewok.window.setRegions", { input: [] }).catch(() => {});
    }
  }

  async function syncCapturePreview() {
    const r = stageRect();
    if (stageMode() !== "mirror" || !r.visible) {
      await host.call("ewok.window.setCapturePreview", { enabled: false }).catch(() => {});
      return;
    }
    await host.call("ewok.window.setCapturePreview", {
      enabled: true,
      targetWinId: mirrorTarget(),
      x: r.x + 2,
      y: r.y + 2,
      w: Math.max(64, r.w - 4),
      h: Math.max(64, r.h - 4),
      radius: 12,
      includeCursor: true,
      fps: 15,
    }).catch(() => {});
  }

  async function detach3d() {
    const id = sub3dId();
    if (!id) return;
    sub3dId.set(null);
    sub3dStatus.set({});
    await host.call("ewok.subsurface.detach", { id }).catch(() => {});
  }

  async function attach3d() {
    const r = stageRect();
    const existing = sub3dId();
    const vis = r.visible ? 1 : 0;
    if (existing) {
      await host.call("ewok.subsurface.cmd", {
        id: existing,
        cmd: `rect ${r.x + 2} ${r.y + 2} ${Math.max(64, r.w - 4)} ${Math.max(64, r.h - 4)} ${vis}`,
      }).catch(() => {});
      return;
    }
    const res = (await host.call("ewok.subsurface.attach", {
      kind: "scene3d",
      x: r.x + 2,
      y: r.y + 2,
      width: Math.max(64, r.w - 4),
      height: Math.max(64, r.h - 4),
    }).catch(() => null)) as { ok?: boolean; id?: string } | null;
    if (res?.ok && res.id) {
      sub3dId.set(res.id);
      await host.call("ewok.subsurface.cmd", { id: res.id, cmd: `scene ${sceneIdx()}` }).catch(() => {});
    }
  }

  async function switchStageMode(next: StageMode) {
    if (stageMode() === next) return;
    stageMode.set(next);
    if (next !== "sub3d") await detach3d();
    await applyBackdrop();
    await applyRegions();
    await syncCapturePreview();
    if (next === "sub3d") await attach3d();
    statusBanner.set(
      next === "mirror"
        ? "Live CAPTURE_FRAME Mirror · 15fps Zero-Copy SHM"
        : next === "portal"
          ? "Click-Through Portal Active · WIN_SET_REGIONS Hole"
          : "120fps Independent Swapchain 3D Subsurface",
    );
  }

  async function refreshWindows() {
    const res = (await host.call("ewok.wm.list", { all: false }).catch(() => null)) as
      | { selfWinId?: number; windows?: WmWin[] }
      | null;
    if (!res) return;
    if (res.selfWinId && res.selfWinId > 0) selfWinId.set(res.selfWinId);
    if (Array.isArray(res.windows)) wins.set(res.windows);
  }

  // Spring choreography on Prism itself
  async function springPulse(targetId?: number) {
    const wid = targetId ?? selfWinId();
    if (wid <= 0) return;
    const op = targetId ? 255 : Math.round((opacityPct() * 255) / 100);
    await host.call("ewok.window.setTransform", {
      winId: wid,
      ease: "out",
      scaleX: 0.9,
      scaleY: 0.9,
      opacity: op,
      durationMs: 110,
    }).catch(() => {});
    setTimeout(() => {
      void host.call("ewok.window.setTransform", {
        winId: wid,
        ease: "spring",
        scaleX: 1.0,
        scaleY: 1.0,
        opacity: op,
        durationMs: 360,
      }).catch(() => {});
    }, 115);
    statusBanner.set(targetId ? `Spring-bounced Window #${wid} via WIN_SET_TRANSFORM` : "Spring Pulse · 120Hz Compositor Tween");
  }

  async function springGlide() {
    const wid = selfWinId();
    if (wid <= 0) return;
    const op = Math.round((opacityPct() * 255) / 100);
    await host.call("ewok.window.setTransform", {
      winId: wid,
      ease: "out",
      tx: 90,
      ty: -28,
      scaleX: 0.96,
      scaleY: 0.96,
      opacity: op,
      durationMs: 170,
    }).catch(() => {});
    setTimeout(() => {
      void host.call("ewok.window.setTransform", {
        winId: wid,
        ease: "spring",
        tx: 0,
        ty: 0,
        scaleX: 1.0,
        scaleY: 1.0,
        opacity: op,
        durationMs: 420,
      }).catch(() => {});
    }, 175);
    statusBanner.set("Spatial Spring Glide · Logical Geometry Untouched");
  }

  async function setOpacity(pct: number) {
    opacityPct.set(pct);
    await host.call("ewok.window.setTransform", {
      ease: "out",
      tx: 0,
      ty: 0,
      scaleX: 1.0,
      scaleY: 1.0,
      opacity: Math.round((pct * 255) / 100),
      durationMs: 200,
    }).catch(() => {});
    statusBanner.set(`Compositor Window Opacity → ${pct}%`);
  }

  // Desktop-wide Mission Control / Expose across ALL NSH & X11 windows!
  async function toggleMissionControl() {
    if (exposeActive()) {
      exposeActive.set(false);
      for (const id of exposeIds) {
        await host.call("ewok.window.setTransform", {
          winId: id,
          reset: true,
          ease: "spring",
          durationMs: 340,
        }).catch(() => {});
      }
      exposeIds = [];
      opacityPct.set(100);
      statusBanner.set("Mission Control Exited · All Windows Restored");
      return;
    }

    await refreshWindows();
    const mapped = wins().filter((w) => w.mapped && w.w > 40 && w.h > 40);
    if (mapped.length === 0) return;

    const d = dispSize();
    const padX = 96;
    const padTop = 96;
    const padBot = 180;
    const cols = mapped.length <= 2 ? mapped.length : mapped.length <= 4 ? 2 : 3;
    const rows = Math.ceil(mapped.length / cols);
    const cellW = (d.w - padX * 2) / cols;
    const cellH = (d.h - padTop - padBot) / rows;

    exposeIds = [];
    for (let i = 0; i < mapped.length; i++) {
      const w = mapped[i];
      const col = i % cols;
      const row = Math.floor(i / cols);
      const targetCx = padX + col * cellW + cellW / 2;
      const targetCy = padTop + row * cellH + cellH / 2;
      const curCx = w.x + w.w / 2;
      const curCy = w.y + w.h / 2;
      const fitScale = Math.min((cellW * 0.86) / Math.max(1, w.w), (cellH * 0.84) / Math.max(1, w.h), 0.78);
      const sc = Math.max(0.22, fitScale);
      exposeIds.push(w.id);
      await host.call("ewok.window.setTransform", {
        winId: w.id,
        ease: "spring",
        tx: Math.round(targetCx - curCx),
        ty: Math.round(targetCy - curCy),
        scaleX: sc,
        scaleY: sc,
        opacity: 255,
        durationMs: 380,
      }).catch(() => {});
    }
    exposeActive.set(true);
    statusBanner.set(`Mission Control Active (${mapped.length} Windows) · Click "Exit Mission Control" or Press Esc`);
  }

  function handleKeyDown(e: { key?: string; code?: string }) {
    const k = e?.key ?? e?.code ?? "";
    if (k === "Escape" && exposeActive()) {
      void toggleMissionControl();
    }
  }
  onEscapeExpose = () => {
    if (exposeActive()) void toggleMissionControl();
  };

  // Startup initialization
  host.on("ewok.connected", (payload: unknown) => {
    const p = payload as { display?: { width?: number; height?: number } } | null;
    if (p?.display?.width && p?.display?.height) {
      dispSize.set({ w: p.display.width, h: p.display.height });
    }
  });

  setTimeout(() => {
    void (async () => {
      const g = (await host.call("ewok.gpu.info", {}).catch(() => null)) as GpuCaps | null;
      if (g) caps.set(g);
      await host.call("ewok.window.setSizeHints", {
        minW: 360,
        minH: 260,
        maxW: 1600,
        maxH: 1100,
        stepW: 2,
        stepH: 2,
      }).catch(() => {});
      await refreshWindows();
      await applyBackdrop();
      await applyRegions();
      await syncCapturePreview();
      // Subtle signature spring pop-in on launch!
      const wid = selfWinId();
      if (wid > 0) {
        await host.call("ewok.window.setTransform", {
          winId: wid,
          ease: "none",
          scaleX: 0.92,
          scaleY: 0.92,
          opacity: 60,
          durationMs: 0,
        }).catch(() => {});
        await host.call("ewok.window.setTransform", {
          winId: wid,
          ease: "spring",
          scaleX: 1.0,
          scaleY: 1.0,
          opacity: 255,
          durationMs: 340,
        }).catch(() => {});
      }
    })();

    setInterval(() => {
      void refreshWindows();
      const sid = sub3dId();
      if (sid) {
        void (async () => {
          const st = (await host.call("ewok.subsurface.status", { id: sid }).catch(() => null)) as
            | Scene3dStatus
            | null;
          if (st?.ok) sub3dStatus.set(st);
        })();
      }
    }, 800);
  }, 40);

  const curTint = () => TINTS[tintIdx()] ?? TINTS[0];
  const tk = () => themeStore.tokens();

  return (
    <View
      onKeyDown={handleKeyDown}
      onLayout={vp.onLayout}
      style={{ flex: 1, width: "100%", height: "100%" }}
    >
      {() => {
        const t = tk();
        const light = t["--is-light"];
        const compact = vp.width() < 760;
        const hideBadges = vp.width() < 920;
        const mode = stageMode();
        const bd = backdropStyle();
        const glass = bd !== "none";
        const accent = t["--color-accent"];
        const accentSoft = t["--color-accent-soft"];
        const onAccent = t["--text-on-accent"];
        const textPrimary = glass ? "#F8FAFC" : t["--text-primary"];
        const textSecondary = glass ? "#CBD5E1" : t["--text-secondary"];
        const textMuted = glass ? "#94A3B8" : t["--text-muted"];
        const bgWindow = mode === "portal" ? "#00000000" : glass ? curTint().shellBg : t["--bg-window"];
        const bgTitlebar = glass ? "#0B101C94" : t["--bg-titlebar"];
        const bgSidebar = glass ? "#0B101C78" : t["--bg-sidebar"];
        const bgStageBar = glass ? "#0B101C6E" : t["--bg-inspector"];
        const bgDeck = glass ? "#0B101C82" : t["--bg-titlebar"];
        const bgControl = glass ? "#FFFFFF12" : t["--bg-control"];
        const bgControlHover = glass ? "#FFFFFF24" : t["--bg-control-hover"];
        const bgSubtle = glass ? "#FFFFFF0B" : t["--bg-card"];
        const borderHairline = glass ? "#FFFFFF1C" : t["--border-hairline"];
        const borderControl = glass ? "#FFFFFF22" : t["--border-control"];
        const badgeAccentBg = glass ? "#38BDF824" : accentSoft;
        const badgeAccentBorder = glass ? "#38BDF855" : accent;
        const badgeAccentText = glass ? "#7DD3FC" : accent;
        const successText = glass ? "#6EE7B7" : t["--color-success"];
        const successBg = glass ? "#10B98126" : t["--color-success-soft"];
        const purpleBg = glass ? "#8B5CF630" : light ? "#EDE9FE" : "#8B5CF628";
        const purpleBorder = glass ? "#A78BFA70" : light ? "#C4B5FD" : "#A78BFA60";
        const purpleText = glass ? "#EDE9FE" : light ? "#6D28D9" : "#DDD6FE";

        return (
    <View
      style={{
        flex: 1,
        width: "100%",
        height: "100%",
        backgroundColor: bgWindow,
        flexDirection: "column",
        overflow: "hidden",
      }}
    >
      {/* ---- Unified In-App Toolbar (adapts across PC, iPad, and iPhone Air) ---- */}
      <View
        style={{
          height: TOP_H,
          paddingHorizontal: compact ? 10 : WIN_METRICS["--win-pad-x"],
          backgroundColor: bgTitlebar,
          borderBottomWidth: 1,
          borderColor: borderHairline,
          flexDirection: "row",
          alignItems: "center",
          justifyContent: "space-between",
          gap: 6,
        }}
      >
        {/* Left: Stage Mode Tabs + Optional Desk HW Badges */}
        <View style={{ flexDirection: "row", alignItems: "center", gap: compact ? 4 : 8 }}>
          <View style={{ flexDirection: "row", gap: compact ? 4 : 6 }}>
            {(
              [
                { id: "mirror", label: compact ? "Mirror" : "Live Mirror" },
                { id: "sub3d", label: compact ? "3D" : "3D Subsurface" },
                { id: "portal", label: "Portal" },
              ] as { id: StageMode; label: string }[]
            ).map((tab) => {
              const active = mode === tab.id;
              return (
                <Button
                  key={tab.id}
                  onPress={() => void switchStageMode(tab.id)}
                  hoverStyle={{ backgroundColor: bgControlHover }}
                  style={{
                    height: 34,
                    paddingHorizontal: compact ? 9 : 11,
                    borderRadius: 7,
                    backgroundColor: active ? badgeAccentBg : bgControl,
                    borderWidth: 1,
                    borderColor: active ? badgeAccentBorder : borderControl,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text
                    style={{
                      fontSize: compact ? 12 : 13,
                      fontWeight: active ? "700" : "500",
                      color: active ? badgeAccentText : textSecondary,
                    }}
                  >
                    {tab.label}
                  </Text>
                </Button>
              );
            })}
          </View>

          {!hideBadges ? (
            () => {
              const c = caps();
              return (
                <View style={{ flexDirection: "row", alignItems: "center", gap: 6, marginLeft: 4 }}>
                  <View
                    style={{
                      paddingHorizontal: 8,
                      height: 28,
                      borderRadius: 11,
                      backgroundColor: badgeAccentBg,
                      borderWidth: 1,
                      borderColor: badgeAccentBorder,
                      justifyContent: "center",
                    }}
                  >
                    <Text style={{ fontSize: 12, fontWeight: "600", color: badgeAccentText }}>
                      {`DESK v${c.deskVersion ?? "1.3"}`}
                    </Text>
                  </View>
                  <View
                    style={{
                      paddingHorizontal: 8,
                      height: 28,
                      borderRadius: 11,
                      backgroundColor: c.g2dAvailable ? successBg : bgControl,
                      borderWidth: 1,
                      borderColor: c.g2dAvailable ? successText : borderControl,
                      justifyContent: "center",
                    }}
                  >
                    <Text
                      style={{
                        fontSize: 12,
                        fontWeight: "600",
                        color: c.g2dAvailable ? successText : textSecondary,
                      }}
                    >
                      {c.g2dAvailable ? "G2D HW" : "CPU"}
                    </Text>
                  </View>
                </View>
              );
            }
          ) : null}
        </View>

        {/* Right: Contextual 3D Scene Controls + Controls Toggle + Mission Control / Portal */}
        <View style={{ flexDirection: "row", alignItems: "center", gap: compact ? 4 : 8 }}>
          {!compact ? (
            () => {
              if (mode === "sub3d") {
                const st = sub3dStatus();
                return (
                  <View style={{ flexDirection: "row", alignItems: "center", gap: 5, marginRight: 4 }}>
                    {SCENES_3D.map((sc) => (
                      <Button
                        key={String(sc.id)}
                        onPress={() => {
                          sceneIdx.set(sc.id);
                          const sid = sub3dId();
                          if (sid) {
                            void host.call("ewok.subsurface.cmd", { id: sid, cmd: `scene ${sc.id}` }).catch(() => {});
                          }
                        }}
                        style={{
                          height: 30,
                          paddingHorizontal: 8,
                          borderRadius: 6,
                          backgroundColor: sceneIdx() === sc.id ? purpleBg : bgControl,
                          borderWidth: 1,
                          borderColor: sceneIdx() === sc.id ? purpleBorder : borderControl,
                          justifyContent: "center",
                        }}
                      >
                        <Text style={{ fontSize: 12, color: sceneIdx() === sc.id ? purpleText : textPrimary }}>
                          {sc.label}
                        </Text>
                      </Button>
                    ))}
                    <Text style={{ fontSize: 12, color: successText, marginLeft: 4 }}>
                      {`${st.fps ?? 0} fps`}
                    </Text>
                  </View>
                );
              }
              return null;
            }
          ) : null}

          {compact ? (
            <Button
              onPress={toggleControls}
              hoverStyle={{ backgroundColor: showControls() ? accent : bgControlHover }}
              style={{
                height: 34,
                paddingHorizontal: 10,
                borderRadius: 7,
                backgroundColor: showControls() ? accent : bgControl,
                borderWidth: 1,
                borderColor: showControls() ? accent : borderControl,
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: 12, fontWeight: "600", color: showControls() ? onAccent : textPrimary }}>
                {showControls() ? "Stage" : "Controls"}
              </Text>
            </Button>
          ) : null}

          {() => {
            const on = exposeActive();
            return (
              <Button
                onPress={() => void toggleMissionControl()}
                hoverStyle={{ backgroundColor: on ? accent : bgControlHover }}
                style={{
                  height: 34,
                  paddingHorizontal: compact ? 9 : 13,
                  borderRadius: 8,
                  backgroundColor: on ? accent : bgControl,
                  borderWidth: 1,
                  borderColor: on ? accent : borderControl,
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Text style={{ fontSize: compact ? 12 : 14, fontWeight: "600", color: on ? onAccent : textPrimary }}>
                  {on ? (compact ? "Exit" : "Exit Mission Control (Esc)") : (compact ? "Expose" : "Mission Control")}
                </Text>
              </Button>
            );
          }}

          {!compact ? (
            () => {
              const portal = mode === "portal";
              return (
                <Button
                  onPress={() => void switchStageMode(portal ? "mirror" : "portal")}
                  hoverStyle={{ backgroundColor: portal ? accent : bgControlHover }}
                  style={{
                    height: 36,
                    paddingHorizontal: 12,
                    borderRadius: 8,
                    backgroundColor: portal ? accent : bgControl,
                    borderWidth: 1,
                    borderColor: portal ? accent : borderControl,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 14, fontWeight: "600", color: portal ? onAccent : textPrimary }}>
                    {portal ? "Close Portal" : "Portal Cutout"}
                  </Text>
                </Button>
              );
            }
          ) : null}
        </View>
      </View>

      {/* ---- Main Body: Adaptive Left Controls + Spatial Stage ---- */}
      <View style={{ flex: 1, flexDirection: "row" }}>
        {/* Left Control Rail (full-width scrollable sheet on compact phone when toggled) */}
        {showControls() ? (
        <Scroll
          scrollbar={false}
          style={{
            width: compact ? undefined : SIDE_W,
            flex: compact ? 1 : undefined,
            height: "100%",
            backgroundColor: bgSidebar,
            borderRightWidth: compact ? 0 : 1,
            borderColor: borderHairline,
          }}
          contentStyle={{
            padding: WIN_METRICS["--win-pad-y"],
            flexDirection: "column",
            justifyContent: "space-between",
            gap: 14,
          }}
        >
          <View style={{ flexDirection: "column", gap: 14 }}>
            {/* Section 1: Compositor Backdrop Glass */}
            <View style={{ flexDirection: "column", gap: 7 }}>
              <Text style={{ fontSize: 12, fontWeight: "700", color: textMuted }}>
                COMPOSITOR GLASS · BACKDROP
              </Text>
              <View style={{ flexDirection: "row", gap: 5 }}>
                {(["acrylic", "blur", "none"] as BackdropStyle[]).map((st) => {
                  const active = bd === st && mode !== "portal";
                  return (
                    <Button
                      key={st}
                      onPress={() => {
                        backdropStyle.set(st);
                        if (st !== "none" && blurRadius() < 4) blurRadius.set(18);
                        if (stageMode() === "portal") stageMode.set("mirror");
                        void applyBackdrop();
                        void applyRegions();
                        void syncCapturePreview();
                        statusBanner.set(`Backdrop Material → ${st.toUpperCase()}`);
                      }}
                      hoverStyle={{ backgroundColor: bgControlHover }}
                      style={{
                        flex: 1,
                        height: 34,
                        borderRadius: 7,
                        backgroundColor: active ? badgeAccentBg : bgControl,
                        borderWidth: 1,
                        borderColor: active ? badgeAccentBorder : borderControl,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text
                        style={{
                          fontSize: 13,
                          fontWeight: active ? "700" : "500",
                          color: active ? badgeAccentText : textSecondary,
                        }}
                      >
                        {st === "acrylic" ? "Acrylic" : st === "blur" ? "Blur" : "Off"}
                      </Text>
                    </Button>
                  );
                })}
              </View>

              {/* Blur Radius Pills */}
              <View style={{ flexDirection: "row", gap: 5 }}>
                {[8, 18, 28].map((r) => {
                  const active = blurRadius() === r && glass;
                  return (
                    <Button
                      key={String(r)}
                      onPress={() => {
                        blurRadius.set(r);
                        if (backdropStyle() === "none") backdropStyle.set("acrylic");
                        void applyBackdrop();
                        statusBanner.set(`Compositor Blur Radius → ${r}px`);
                      }}
                      hoverStyle={{ backgroundColor: bgControlHover }}
                      style={{
                        flex: 1,
                        height: 30,
                        borderRadius: 6,
                        backgroundColor: active ? badgeAccentBg : bgSubtle,
                        borderWidth: 1,
                        borderColor: active ? badgeAccentBorder : borderHairline,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text style={{ fontSize: 12, color: active ? badgeAccentText : textMuted }}>
                        {`${r}px`}
                      </Text>
                    </Button>
                  );
                })}
              </View>

              {/* Tint Swatches */}
              <View style={{ flexDirection: "row", gap: 7, paddingTop: 2 }}>
                {TINTS.map((sw, idx) => {
                  const active = tintIdx() === idx;
                  return (
                    <Button
                      key={sw.id}
                      onPress={() => {
                        tintIdx.set(idx);
                        if (backdropStyle() === "none") {
                          backdropStyle.set("acrylic");
                          if (blurRadius() < 4) blurRadius.set(18);
                        }
                        void applyBackdrop();
                        statusBanner.set(`Glass Tint → ${sw.label}`);
                      }}
                      style={{
                        flex: 1,
                        height: 28,
                        borderRadius: 11,
                        backgroundColor: sw.swatch,
                        borderWidth: active ? 2 : 1,
                        borderColor: active ? (light ? "#1D1D1F" : "#FFFFFF") : borderControl,
                      }}
                    />
                  );
                })}
              </View>
            </View>

            {/* Section 2: Spring Visual Transform */}
            <View style={{ flexDirection: "column", gap: 7 }}>
              <Text style={{ fontSize: 12, fontWeight: "700", color: textMuted }}>
                120HZ SPRING · WIN_SET_TRANSFORM
              </Text>
              <View style={{ flexDirection: "row", gap: 6 }}>
                <Button
                  onPress={() => void springPulse()}
                  hoverStyle={{ backgroundColor: bgControlHover }}
                  style={{
                    flex: 1,
                    height: 36,
                    borderRadius: 7,
                    backgroundColor: purpleBg,
                    borderWidth: 1,
                    borderColor: purpleBorder,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 13, fontWeight: "600", color: purpleText }}>Spring Pop</Text>
                </Button>
                <Button
                  onPress={() => void springGlide()}
                  hoverStyle={{ backgroundColor: bgControlHover }}
                  style={{
                    flex: 1,
                    height: 36,
                    borderRadius: 7,
                    backgroundColor: badgeAccentBg,
                    borderWidth: 1,
                    borderColor: badgeAccentBorder,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 13, fontWeight: "600", color: badgeAccentText }}>Spatial Glide</Text>
                </Button>
              </View>

              <View style={{ flexDirection: "row", gap: 5 }}>
                {[100, 85, 65, 45].map((pct) => {
                  const active = opacityPct() === pct;
                  return (
                    <Button
                      key={String(pct)}
                      onPress={() => void setOpacity(pct)}
                      hoverStyle={{ backgroundColor: bgControlHover }}
                      style={{
                        flex: 1,
                        height: 30,
                        borderRadius: 6,
                        backgroundColor: active ? badgeAccentBg : bgSubtle,
                        borderWidth: 1,
                        borderColor: active ? badgeAccentBorder : borderHairline,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text style={{ fontSize: 12, color: active ? badgeAccentText : textMuted }}>
                        {`${pct}%`}
                      </Text>
                    </Button>
                  );
                })}
              </View>
            </View>

            {/* Section 3: Compositor Cursor Lab */}
            <View style={{ flexDirection: "column", gap: 7 }}>
              <Text style={{ fontSize: 12, fontWeight: "700", color: textMuted }}>
                NATIVE CURSOR LAB · 12 GLYPHS
              </Text>
              <View style={{ flexDirection: "row", flexWrap: "wrap", gap: 5 }}>
                {CURSORS.map((c) => {
                  const active = activeCursor() === c.id;
                  return (
                    <Button
                      key={c.id}
                      onPress={() => {
                        activeCursor.set(c.id);
                        void host.call("ewok.window.setCursor", { cursor: c.id }).catch(() => {});
                        statusBanner.set(`Compositor Cursor → ${c.label}`);
                      }}
                      hoverStyle={{ backgroundColor: bgControlHover }}
                      style={{
                        width: 84,
                        height: 30,
                        borderRadius: 6,
                        backgroundColor: active ? successBg : bgControl,
                        borderWidth: 1,
                        borderColor: active ? successText : borderControl,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text style={{ fontSize: 12, color: active ? successText : textSecondary }}>
                        {c.label}
                      </Text>
                    </Button>
                  );
                })}
              </View>
            </View>
          </View>

          {/* Bottom Capability Summary */}
          <View
            style={{
              padding: 9,
              borderRadius: 10,
              backgroundColor: bgSubtle,
              borderWidth: 1,
              borderColor: borderHairline,
              gap: 3,
            }}
          >
            <Text style={{ fontSize: 12, fontWeight: "700", color: badgeAccentText }}>
              BEYOND XSERVERD
            </Text>
            <Text style={{ fontSize: 12, color: textMuted }}>
              Backdrop · Spring · Regions · Capture · Subsurface · G2D
            </Text>
          </View>
        </Scroll>
        ) : null}

        {/* Right Spatial Stage + Bottom Live Window Deck (hidden while compact Controls sheet is open) */}
        {!(compact && showControls()) ? (
        <View style={{ flex: 1, minWidth: 0, height: "100%", flexDirection: "column" }}>
          {/* Center Viewport: Live Mirror / 3D Subsurface / Transparent Click-Through Portal */}
          <View
            style={{
              flex: 1,
              padding: STAGE_PAD,
              backgroundColor: mode === "portal" ? "#00000000" : glass ? "#070B1324" : t["--bg-window"],
            }}
          >
            {mode === "portal" ? (
              <View
                style={{
                  flex: 1,
                  borderRadius: 14,
                  backgroundColor: "#00000000",
                  borderWidth: 2,
                  borderColor: "#22D3EEAA",
                  alignItems: "center",
                  justifyContent: "flex-end",
                  paddingBottom: 14,
                }}
              >
                <View
                  style={{
                    paddingHorizontal: 14,
                    height: 32,
                    borderRadius: 13,
                    backgroundColor: "#082F49D8",
                    borderWidth: 1,
                    borderColor: "#22D3EE99",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 13, fontWeight: "600", color: "#CFFAFE" }}>
                    WIN_SET_REGIONS Active · Click Straight Through This Hole To Windows Below
                  </Text>
                </View>
              </View>
            ) : (
              <View
                style={{
                  flex: 1,
                  borderRadius: 14,
                  backgroundColor: glass ? "#05080FB8" : t["--bg-stage"],
                  borderWidth: 1,
                  borderColor: exposeActive() ? accent : borderControl,
                }}
              />
            )}
          </View>

          {/* Bottom Live Window Deck (Mirror / Bounce / Focus any NSH or X11 window!) */}
          <View
            style={{
              height: DECK_H,
              paddingHorizontal: 14,
              paddingVertical: 10,
              backgroundColor: bgDeck,
              borderTopWidth: 1,
              borderColor: borderHairline,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              gap: 10,
            }}
          >
            <View style={{ flex: 1, flexDirection: "row", alignItems: "center", gap: 8 }}>
              {/* Full Desktop Mirror Card */}
              <Button
                onPress={() => {
                  mirrorTarget.set(0);
                  if (stageMode() !== "mirror") void switchStageMode("mirror");
                  else void syncCapturePreview();
                  statusBanner.set("Full Desktop");
                }}
                hoverStyle={{ backgroundColor: bgControlHover }}
                style={{
                  width: 124,
                  height: 68,
                  padding: 7,
                  borderRadius: 9,
                  backgroundColor: mirrorTarget() === 0 && mode === "mirror" ? badgeAccentBg : bgSubtle,
                  borderWidth: 1,
                  borderColor: mirrorTarget() === 0 && mode === "mirror" ? badgeAccentBorder : borderControl,
                  flexDirection: "column",
                  justifyContent: "space-between",
                }}
              >
                <Text style={{ fontSize: 10, fontWeight: "700", color: badgeAccentText }}>LIVE DISPLAY</Text>
                <Text style={{ fontSize: 12, fontWeight: "600", color: textPrimary }}>Full Desktop</Text>
                <Text style={{ fontSize: 10, color: textMuted }}>All Layers</Text>
              </Button>

              {/* Live Window Cards (NSH + Legacy X11 Apps) */}
              {() =>
                wins()
                  .filter((w) => w.mapped)
                  .slice(0, 2)
                  .map((w) => {
                    const xapp = isXApp(w);
                    const selected = mirrorTarget() === w.id && mode === "mirror";
                    return (
                      <View
                        key={String(w.id)}
                        style={{
                          width: 146,
                          height: 68,
                          padding: 7,
                          borderRadius: 9,
                          backgroundColor: selected ? purpleBg : bgSubtle,
                          borderWidth: 1,
                          borderColor: selected ? purpleBorder : borderControl,
                          flexDirection: "column",
                          justifyContent: "space-between",
                        }}
                      >
                        <View style={{ flexDirection: "row", justifyContent: "space-between", alignItems: "center", gap: 4 }}>
                          <Text numberOfLines={1} style={{ fontSize: 11, fontWeight: "600", color: textPrimary }}>
                            {(w.title || w.app || `Win #${w.id}`).slice(0, 10)}
                          </Text>
                          <Text
                            style={{
                              fontSize: 10,
                              fontWeight: "700",
                              color: xapp ? t["--color-warning"] : successText,
                            }}
                          >
                            {xapp ? "X11" : "NSH"}
                          </Text>
                        </View>
                        <View style={{ flexDirection: "row", gap: 4 }}>
                          <Button
                            onPress={() => {
                              mirrorTarget.set(w.id);
                              if (stageMode() !== "mirror") void switchStageMode("mirror");
                              else void syncCapturePreview();
                              statusBanner.set(`Mirroring #${w.id}`);
                            }}
                            style={{
                              flex: 1,
                              height: 24,
                              borderRadius: 5,
                              backgroundColor: bgControl,
                              borderWidth: 1,
                              borderColor: borderHairline,
                              alignItems: "center",
                              justifyContent: "center",
                            }}
                          >
                            <Text style={{ fontSize: 11, color: textPrimary }}>Mirror</Text>
                          </Button>
                          <Button
                            onPress={() => void springPulse(w.id)}
                            style={{
                              flex: 1,
                              height: 24,
                              borderRadius: 5,
                              backgroundColor: purpleBg,
                              borderWidth: 1,
                              borderColor: purpleBorder,
                              alignItems: "center",
                              justifyContent: "center",
                            }}
                          >
                            <Text style={{ fontSize: 11, color: purpleText }}>Bounce</Text>
                          </Button>
                        </View>
                      </View>
                    );
                  })
              }
            </View>

            {/* Live Status Indicator */}
            {!compact ? (
              <View style={{ flex: 1, minWidth: 0, alignItems: "flex-end", justifyContent: "center", paddingLeft: 8 }}>
                <Text numberOfLines={2} style={{ fontSize: 11, color: textMuted, textAlign: "right" }}>{statusBanner()}</Text>
              </View>
            ) : null}
          </View>
        </View>
        ) : null}
      </View>
    </View>
        );
      }}
    </View>
  );
}

mount(() => (
  <Window
    id="main"
    title="Prism"
    transparent
    onKeyDown={(e: { key?: string; code?: string }) => {
      const k = e?.key ?? e?.code ?? "";
      if (k === "Escape") onEscapeExpose?.();
    }}
    defaultPosition="center"
    defaultSize={{ width: 840, height: 530 }}
  >
    {App}
  </Window>
));
