// System Settings — Pure-NSH Responsive Apple-Style Settings for EwokOS Desktop
// Controls live compositor themes (/etc/desk/theme.json), real-time Desk v1.2 frosted
// acrylic glass (WIN_SET_BACKDROP), shell appearance & wallpaper (/etc/desk/settings.json
// + ewok.settings.broadcast), fonts (/etc/desk/fonts.json), and hardware telemetry.

import { host, Image, mount, Scroll, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";
import { AppearancePane, DockPane, WallpaperPane } from "./AppearancePanes";
import {
  DEFAULT_PREFS,
  type DisplayInfo,
  type FontsConfig,
  glassTintById,
  type GpuInfo,
  NAV_ICONS,
  paletteFor,
  SECTIONS,
  type SectionId,
  type SystemPrefs,
} from "./data";
import { DisplayPane, GeneralPane } from "./SystemPanes";

const WIN_CORNER_R = 20;

function App() {
  const section = signal<SectionId>("appearance");
  const prefs = signal<SystemPrefs>(DEFAULT_PREFS);
  const displayInfo = signal<DisplayInfo>({});
  const gpuInfo = signal<GpuInfo>({});
  const fontsCfg = signal<FontsConfig>({});
  const switchingRes = signal<string | null>(null);
  const statusMsg = signal<string>("");
  const selfWinId = signal<number>(0);

  let statusTimer: ReturnType<typeof setTimeout> | null = null;
  const flashStatus = (msg: string) => {
    statusMsg.set(msg);
    if (statusTimer) clearTimeout(statusTimer);
    statusTimer = setTimeout(() => statusMsg.set(""), 2200);
  };

  const readJson = async <T,>(path: string): Promise<T | null> => {
    try {
      const res = (await host.call("ewok.fs.read", { path })) as { ok?: boolean; text?: string };
      if (res?.ok && res.text) return JSON.parse(res.text) as T;
    } catch {}
    return null;
  };

  const writeJson = async (path: string, data: unknown): Promise<boolean> => {
    try {
      const res = (await host.call("ewok.fs.write", {
        path,
        text: `${JSON.stringify(data, null, 2)}\n`,
      })) as { ok?: boolean };
      return res?.ok === true;
    } catch {
      return false;
    }
  };

  const ensureSelfWinId = async (): Promise<number> => {
    const cur = selfWinId();
    if (cur > 0) return cur;
    try {
      const res = (await host.call("ewok.window.selfId", {})) as { winId?: number } | null;
      if (res?.winId && res.winId > 0) {
        selfWinId.set(res.winId);
        return res.winId;
      }
    } catch {}
    return 0;
  };

  const syncBackdrop = async (p: SystemPrefs) => {
    if (p.theme === "prism-glass") {
      const gt = glassTintById(p.glassTint);
      await host
        .call("ewok.window.setBackdrop", {
          style: p.glassStyle ?? "acrylic",
          radius: p.glassRadius ?? 18,
          tint: gt.argb,
          cornerRadius: WIN_CORNER_R,
        })
        .catch(() => {});
    } else {
      await host
        .call("ewok.window.setBackdrop", {
          style: "none",
          radius: 0,
          tint: 0,
          cornerRadius: WIN_CORNER_R,
        })
        .catch(() => {});
    }
  };

  const applyPrefs = async (patch: Partial<SystemPrefs>, label = "Applied") => {
    const prev = prefs();
    const next: SystemPrefs = { ...prev, ...patch };
    const backdropChanged =
      patch.theme !== undefined ||
      patch.glassStyle !== undefined ||
      patch.glassRadius !== undefined ||
      patch.glassTint !== undefined;
    const enteringGlass = prev.theme !== "prism-glass" && next.theme === "prism-glass";
    const leavingGlass = prev.theme === "prism-glass" && next.theme !== "prism-glass";

    // Broadcast ONLY the patched keys so switching theme never overwrites the
    // active desktop wallpaper or other unrelated preferences.
    const broadcastPromise = host.call("ewok.settings.broadcast", patch).catch(() => {});

    if (backdropChanged && enteringGlass) {
      // Enable compositor blur BEFORE painting the translucent glass surface
      // so the window never flashes ghost-transparent.
      await syncBackdrop(next);
      prefs.set(next);
    } else if (backdropChanged && leavingGlass) {
      // Paint the opaque surface first, then turn off blur on the next tick.
      prefs.set(next);
      setTimeout(() => {
        void syncBackdrop(next);
      }, 20);
    } else {
      if (backdropChanged && next.theme === "prism-glass") {
        await syncBackdrop(next);
      }
      prefs.set(next);
    }

    await broadcastPromise;
    flashStatus(label);

    const writes: Promise<unknown>[] = [writeJson("/etc/desk/settings.json", next)];
    if (patch.theme !== undefined) {
      writes.push(writeJson("/etc/desk/theme.json", { theme: next.theme }));
    }
    await Promise.all(writes);
  };

  const selectResolution = async (width: number, height: number) => {
    const cur = displayInfo();
    if (cur.width === width && cur.height === height) return;
    if (switchingRes() !== null) return;
    const key = `${width}x${height}`;
    switchingRes.set(key);
    try {
      const res = (await host.call("ewok.display.setMode", { width, height })) as {
        ok?: boolean;
        display?: DisplayInfo;
        error?: string;
      };
      if (res?.ok) {
        if (res.display) displayInfo.set(res.display);
        else displayInfo.set({ ...cur, width, height });
        flashStatus(`Display: ${width} × ${height}`);
      } else {
        flashStatus(res?.error ?? "Mode switch failed");
      }
    } catch {
      flashStatus("Mode switch failed");
    } finally {
      switchingRes.set(null);
    }
  };

  const selectFont = async (fontName: string) => {
    const cur = fontsCfg();
    const next: FontsConfig = {
      version: cur.version ?? 1,
      default: fontName,
      roles: { ...(cur.roles ?? {}), default: fontName, ui: fontName, mono: fontName, title: fontName },
      families: cur.families ?? [],
    };
    fontsCfg.set(next);
    await writeJson("/etc/desk/fonts.json", next);
    flashStatus(`Font: ${fontName}`);
  };

  const launchApp = async (path: string, args: string[]) => {
    try {
      await host.call("ewok.sys.launch", { path, args });
    } catch {}
  };

  host.on("ewok.connected", (ev: unknown) => {
    const d = (ev as { display?: DisplayInfo } | null)?.display;
    if (d && typeof d.width === "number" && typeof d.height === "number") {
      displayInfo.set(d);
    }
  });

  setTimeout(() => {
    void (async () => {
      await ensureSelfWinId();
      await host
        .call("ewok.window.setSizeHints", {
          minW: 640,
          minH: 440,
          maxW: 1600,
          maxH: 1100,
          stepW: 2,
          stepH: 2,
        })
        .catch(() => {});
      const [themeFile, savedSettings, liveSettings, shellCfg, disp, gpu, fonts] = await Promise.all([
        readJson<{ theme?: string }>("/etc/desk/theme.json"),
        readJson<Partial<SystemPrefs>>("/etc/desk/settings.json"),
        readJson<Partial<SystemPrefs>>("/tmp/desk-settings.json"),
        readJson<{ desktop?: { title?: string; subtitle?: string } }>("/etc/desk/shell.json"),
        host.call("ewok.display.info", {}).catch(() => ({})) as Promise<DisplayInfo>,
        host.call("ewok.gpu.info", {}).catch(() => ({})) as Promise<GpuInfo>,
        readJson<FontsConfig>("/etc/desk/fonts.json"),
      ]);
      const loaded: SystemPrefs = {
        ...DEFAULT_PREFS,
        ...(shellCfg?.desktop?.title ? { desktopTitle: shellCfg.desktop.title } : {}),
        ...(typeof shellCfg?.desktop?.subtitle === "string"
          ? { desktopSubtitle: shellCfg.desktop.subtitle }
          : {}),
        ...(themeFile?.theme ? { theme: themeFile.theme } : {}),
        ...(savedSettings ?? {}),
        ...(liveSettings ?? {}),
      };
      prefs.set(loaded);
      await syncBackdrop(loaded);
      if (disp) displayInfo.set(disp);
      if (gpu) gpuInfo.set(gpu);
      if (fonts) fontsCfg.set(fonts);
    })();
  }, 30);

  return (
    <View style={{ flex: 1, width: "100%", height: "100%", flexDirection: "column" }}>
      {() => {
        const p = prefs();
        const ui = paletteFor(p.theme, p.accent, p.glassTint);
        const curSection = section();
        const curDisplay = displayInfo();
        const curGpu = gpuInfo();
        const curFonts = fontsCfg();
        const curSwitching = switchingRes();
        const activeTitle = SECTIONS.find((s) => s.id === curSection)?.label ?? "Settings";

        return (
          <View
            style={{
              flex: 1,
              width: "100%",
              height: "100%",
              backgroundColor: ui.bg,
              flexDirection: "column",
              overflow: "hidden",
            }}
          >
            {/* Body: Sidebar + Scrollable Detail Pane (deskd draws the unified native window frame) */}
            <View style={{ flex: 1, flexDirection: "row", overflow: "hidden" }}>
              {/* Left Sidebar */}
              <View
                style={{
                  width: 200,
                  height: "100%",
                  backgroundColor: ui.sidebar,
                  borderRightWidth: 1,
                  borderColor: ui.hairline,
                  paddingVertical: 14,
                  paddingHorizontal: 10,
                  flexDirection: "column",
                  justifyContent: "space-between",
                }}
              >
                <View style={{ flexDirection: "column", gap: 4 }}>
                  <Text
                    style={{
                      fontSize: 13,
                      fontWeight: "600",
                      color: ui.muted,
                      paddingHorizontal: 12,
                      marginBottom: 8,
                    }}
                  >
                    SYSTEM SETTINGS
                  </Text>
                  {SECTIONS.map((s) => {
                    const active = curSection === s.id;
                    return (
                      <Button
                        key={s.id}
                        onPress={() => section.set(s.id)}
                        hoverStyle={{ backgroundColor: active ? ui.accent : ui.rowHover }}
                        style={{
                          height: 44,
                          paddingHorizontal: 12,
                          borderRadius: 9,
                          backgroundColor: active ? ui.accent : "transparent",
                          flexDirection: "row",
                          alignItems: "center",
                          gap: 12,
                        }}
                      >
                        <Image src={NAV_ICONS[s.id]} style={{ width: 26, height: 26 }} />
                        <Text
                          style={{
                            fontSize: 15,
                            fontWeight: active ? "600" : "400",
                            color: active ? "#ffffff" : ui.text,
                          }}
                        >
                          {s.label}
                        </Text>
                      </Button>
                    );
                  })}
                </View>

                <Text style={{ fontSize: 12, color: ui.muted, paddingHorizontal: 12 }}>
                  EwokOS · Desk v1.2
                </Text>
              </View>

              {/* Right Responsive Detail Pane */}
              <View style={{ flex: 1, height: "100%", flexDirection: "column" }}>
                <Scroll scrollbar={false} style={{ flex: 1 }} contentStyle={{ padding: 20 }}>
                  {curSection === "appearance" ? (
                    <AppearancePane
                      ui={ui}
                      p={p}
                      onApply={(patch, label) => void applyPrefs(patch, label)}
                      onReset={() => void applyPrefs(DEFAULT_PREFS, "Reset to defaults")}
                    />
                  ) : curSection === "wallpaper" ? (
                    <WallpaperPane
                      ui={ui}
                      p={p}
                      onApply={(patch, label) => void applyPrefs(patch, label)}
                      onReset={() => void applyPrefs(DEFAULT_PREFS, "Reset to defaults")}
                    />
                  ) : curSection === "dock" ? (
                    <DockPane
                      ui={ui}
                      p={p}
                      onApply={(patch, label) => void applyPrefs(patch, label)}
                      onReset={() => void applyPrefs(DEFAULT_PREFS, "Reset to defaults")}
                    />
                  ) : curSection === "display" ? (
                    <DisplayPane
                      ui={ui}
                      display={curDisplay}
                      gpu={curGpu}
                      fonts={curFonts}
                      switchingRes={curSwitching}
                      onSelectResolution={(w, h) => void selectResolution(w, h)}
                      onSelectFont={(name) => void selectFont(name)}
                    />
                  ) : (
                    <GeneralPane ui={ui} onLaunch={(path, args) => void launchApp(path, args)} />
                  )}
                </Scroll>

                {/* Subtle Bottom Status Strip */}
                <View
                  style={{
                    height: 36,
                    paddingHorizontal: 18,
                    borderTopWidth: 1,
                    borderColor: ui.hairline,
                    backgroundColor: ui.isGlass ? "#0B101C55" : "transparent",
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                  }}
                >
                  <Text style={{ fontSize: 12, color: ui.muted }}>
                    {ui.isGlass
                      ? `${activeTitle} · PRISM GLASS (${p.glassStyle ?? "acrylic"}, ${p.glassRadius ?? 18}px blur)`
                      : `${activeTitle} · Saved to /etc/desk/`}
                  </Text>
                  {() => {
                    const msg = statusMsg();
                    return msg ? (
                      <Text style={{ fontSize: 12, fontWeight: "600", color: ui.accent }}>
                        {msg}
                      </Text>
                    ) : null;
                  }}
                </View>
              </View>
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
    title="System Settings"
    transparent
    defaultPosition="center"
    defaultSize={{ width: 820, height: 520 }}
  >
    {App}
  </Window>
));
