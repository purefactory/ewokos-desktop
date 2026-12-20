// System Settings — Pure-NSH Responsive Apple-Style Settings for EwokOS Desktop
// Controls live compositor themes (/etc/desk/theme.json), shell appearance & wallpaper
// (/etc/desk/settings.json + ewok.settings.broadcast), fonts (/etc/desk/fonts.json),
// and live hardware telemetry from deskd & /dev/g2d.

import { host, Image, mount, Scroll, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";
import { AppearancePane, DockPane, WallpaperPane } from "./AppearancePanes";
import {
  DEFAULT_PREFS,
  type DisplayInfo,
  type FontsConfig,
  type GpuInfo,
  NAV_ICONS,
  paletteFor,
  SECTIONS,
  type SectionId,
  type SystemPrefs,
} from "./data";
import { DisplayPane, GeneralPane } from "./SystemPanes";

function App() {
  const section = signal<SectionId>("appearance");
  const prefs = signal<SystemPrefs>(DEFAULT_PREFS);
  const displayInfo = signal<DisplayInfo>({});
  const gpuInfo = signal<GpuInfo>({});
  const fontsCfg = signal<FontsConfig>({});
  const statusMsg = signal<string>("");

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

  const applyPrefs = async (patch: Partial<SystemPrefs>, label = "Applied") => {
    const next: SystemPrefs = { ...prefs(), ...patch };
    prefs.set(next);
    if (patch.theme !== undefined) {
      await writeJson("/etc/desk/theme.json", { theme: next.theme });
      try {
        await host.call("ewok.fs.write", { path: "/tmp/desk-theme.txt", text: next.theme });
      } catch {}
    }
    await writeJson("/etc/desk/settings.json", next);
    try {
      await host.call("ewok.settings.broadcast", next);
    } catch {}
    flashStatus(label);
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

  setTimeout(() => {
    void (async () => {
      const [themeFile, savedSettings, shellCfg, disp, gpu, fonts] = await Promise.all([
        readJson<{ theme?: string }>("/etc/desk/theme.json"),
        readJson<Partial<SystemPrefs>>("/etc/desk/settings.json"),
        readJson<{ desktop?: { title?: string; subtitle?: string } }>("/etc/desk/shell.json"),
        host.call("ewok.display.info", {}).catch(() => ({})) as Promise<DisplayInfo>,
        host.call("ewok.gpu.info", {}).catch(() => ({})) as Promise<GpuInfo>,
        readJson<FontsConfig>("/etc/desk/fonts.json"),
      ]);
      prefs.set({
        ...DEFAULT_PREFS,
        ...(shellCfg?.desktop?.title ? { desktopTitle: shellCfg.desktop.title } : {}),
        ...(typeof shellCfg?.desktop?.subtitle === "string"
          ? { desktopSubtitle: shellCfg.desktop.subtitle }
          : {}),
        ...(themeFile?.theme ? { theme: themeFile.theme } : {}),
        ...(savedSettings ?? {}),
      });
      if (disp) displayInfo.set(disp);
      if (gpu) gpuInfo.set(gpu);
      if (fonts) fontsCfg.set(fonts);
    })();
  }, 0);

  return (
    <View style={{ flex: 1, width: "100%", height: "100%", flexDirection: "row" }}>
      {() => {
        const p = prefs();
        const ui = paletteFor(p.theme, p.accent);
        const curSection = section();
        const activeTitle = SECTIONS.find((s) => s.id === curSection)?.label ?? "Settings";

        return (
          <View
            style={{
              flex: 1,
              width: "100%",
              height: "100%",
              flexDirection: "row",
              backgroundColor: ui.bg,
            }}
          >
            {/* Left Sidebar */}
            <View
              style={{
                width: 216,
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
                    fontSize: 11,
                    fontWeight: "600",
                    color: ui.muted,
                    paddingHorizontal: 10,
                    marginBottom: 6,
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
                        height: 36,
                        paddingHorizontal: 10,
                        borderRadius: 8,
                        backgroundColor: active ? ui.accent : "transparent",
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 10,
                      }}
                    >
                      <Image src={NAV_ICONS[s.id]} style={{ width: 22, height: 22 }} />
                      <Text
                        style={{
                          fontSize: 13,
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

              <Text style={{ fontSize: 11, color: ui.muted, paddingHorizontal: 10 }}>
                EwokOS · Desk v1.1
              </Text>
            </View>

            {/* Right Responsive Detail Pane */}
            <View style={{ flex: 1, height: "100%", flexDirection: "column" }}>
              <View
                style={{
                  height: 52,
                  paddingHorizontal: 22,
                  borderBottomWidth: 1,
                  borderColor: ui.hairline,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                }}
              >
                <Text style={{ fontSize: 17, fontWeight: "700", color: ui.text }}>{activeTitle}</Text>
                {() => {
                  const msg = statusMsg();
                  return msg ? (
                    <View
                      style={{
                        paddingHorizontal: 10,
                        paddingVertical: 4,
                        borderRadius: 12,
                        backgroundColor: ui.surface,
                      }}
                    >
                      <Text style={{ fontSize: 11, fontWeight: "500", color: ui.secondary }}>
                        {msg}
                      </Text>
                    </View>
                  ) : null;
                }}
              </View>

              <Scroll style={{ flex: 1 }} contentStyle={{ padding: 20 }}>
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
                    display={displayInfo()}
                    gpu={gpuInfo()}
                    fonts={fontsCfg()}
                    onSelectFont={(name) => void selectFont(name)}
                  />
                ) : (
                  <GeneralPane ui={ui} onLaunch={(path, args) => void launchApp(path, args)} />
                )}
              </Scroll>
            </View>
          </View>
        );
      }}
    </View>
  );
}

mount(() => (
  <Window id="main" defaultSize={{ width: 860, height: 580 }}>
    {App}
  </Window>
));
