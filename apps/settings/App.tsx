// System Settings — Pure-NSH Responsive Apple-Style Settings for EwokOS Desktop
// Controls live compositor themes (/etc/desk/theme.json), real-time Desk v1.2 frosted
// acrylic glass (WIN_SET_BACKDROP), shell appearance & wallpaper (/etc/desk/settings.json
// + ewok.settings.broadcast), Wi-Fi & Bluetooth toggles, fonts (/etc/desk/fonts.json),
// and device About telemetry.
//
// Layout adapts cleanly to device width:
//   - iPhone / compact (< 680pt): Authentic iOS grouped Settings list with animated
//     slide-in push navigation (`‹ Settings` back bar + left-edge swipe-right pop).
//   - iPad / Desktop (>= 680pt): macOS / iPadOS grouped sidebar + detail split view.

import { host, Image, mount, Scroll, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";
import { AppearancePane, DockPane, WallpaperPane } from "./AppearancePanes";
import {
  AboutPane,
  BluetoothPane,
  liveBt,
  liveNet,
  liveWifi,
  refreshConnectivity,
  WifiPane,
} from "./ConnectivityPanes";
import {
  DEFAULT_PREFS,
  type DisplayInfo,
  evictResolvedTheme,
  fetchResolvedTheme,
  FLUENT_SECTION_TITLES,
  type FontsConfig,
  getResolvedTheme,
  type GpuInfo,
  loadThemeCatalog,
  NAV_ICONS,
  NAV_ICONS_FLUENT,
  NAV_ICONS_GREEN,
  paletteFor,
  registerResolvedTheme,
  resolveTokens,
  SECTION_GROUPS,
  SECTIONS,
  type SectionId,
  type SystemPrefs,
  type ThemeCatalogEntry,
  THEMES,
  wallpaperById,
} from "./data";
import { KeyboardPane } from "./KeyboardPane";
import { createResponsive } from "./shared/responsive";
import { setupAppState } from "./shared/state";
import { WIN_METRICS } from "./shared/theme";
import { DisplayPane, GeneralPane } from "./SystemPanes";

const WIN_CORNER_R = WIN_METRICS["--win-radius"];

function easeOutCubic(t: number): number {
  const inv = 1 - Math.max(0, Math.min(1, t));
  return 1 - inv * inv * inv;
}

type SwipeBackEvent = {
  position?: { x: number; y: number };
  pagePosition?: { x: number; y: number };
  touches?: Array<{ position?: { x: number; y: number }; pagePosition?: { x: number; y: number } }>;
};

function readPt(ev?: SwipeBackEvent): { x: number; y: number } | null {
  if (!ev) return null;
  if (ev.pagePosition) return ev.pagePosition;
  if (ev.touches?.[0]?.pagePosition) return ev.touches[0].pagePosition;
  if (ev.position) return ev.position;
  if (ev.touches?.[0]?.position) return ev.touches[0].position;
  return null;
}

function App() {
  const vp = createResponsive({ defaultWidth: 820, defaultHeight: 520 });
  const section = signal<SectionId>("appearance");
  // Compact iOS push navigation state: null = root Settings list, non-null = pushed detail screen.
  const compactDetail = signal<SectionId | null>(null);
  const slideProgress = signal<number>(0);

  setupAppState<{ section?: string; compactDetail?: string | null }>({
    capture: () => ({
      section: section(),
      compactDetail: compactDetail(),
    }),
    restore: (st) => {
      if (typeof st.section === "string" && SECTIONS.some((s) => s.id === st.section)) {
        section.set(st.section as SectionId);
      }
      if (typeof st.compactDetail === "string" && SECTIONS.some((s) => s.id === st.compactDetail)) {
        compactDetail.set(st.compactDetail as SectionId);
        slideProgress.set(1);
      }
    },
  });

  const prefs = signal<SystemPrefs>(DEFAULT_PREFS);
  const themeCatalog = signal<ThemeCatalogEntry[]>([...THEMES]);
  const displayInfo = signal<DisplayInfo>({});
  const gpuInfo = signal<GpuInfo>({});
  const fontsCfg = signal<FontsConfig>({});
  const switchingRes = signal<string | null>(null);
  const shellMode = signal<"desktop" | "mobile" | "loading">("loading");
  const switchingShell = signal<boolean>(false);
  const statusMsg = signal<string>("");
  const selfWinId = signal<number>(0);

  let statusTimer: ReturnType<typeof setTimeout> | null = null;
  const flashStatus = (msg: string) => {
    statusMsg.set(msg);
    if (statusTimer) clearTimeout(statusTimer);
    statusTimer = setTimeout(() => statusMsg.set(""), 2200);
  };

  let slideTimer: ReturnType<typeof setInterval> | null = null;
  const stopSlideAnim = () => {
    if (slideTimer !== null) {
      clearInterval(slideTimer);
      slideTimer = null;
    }
  };

  const animateSlideTo = (target: number, durationMs = 220, onDone?: () => void) => {
    stopSlideAnim();
    const start = slideProgress();
    if (Math.abs(target - start) < 0.01) {
      slideProgress.set(target);
      onDone?.();
      return;
    }
    const t0 = Date.now();
    slideTimer = setInterval(() => {
      const p = Math.min(1, (Date.now() - t0) / durationMs);
      slideProgress.set(start + (target - start) * easeOutCubic(p));
      if (p >= 1) {
        slideProgress.set(target);
        stopSlideAnim();
        onDone?.();
      }
    }, 16);
  };

  const pushCompactSection = (id: SectionId) => {
    section.set(id);
    compactDetail.set(id);
    animateSlideTo(1, 220);
  };

  const popCompactSection = () => {
    animateSlideTo(0, 200, () => {
      compactDetail.set(null);
    });
  };

  // Interactive iOS left-edge swipe right to pop back to the root Settings list.
  let edgeSwipe: { startX: number; startY: number; active: boolean } | null = null;
  const onDetailPointerDown = (ev?: SwipeBackEvent) => {
    if (!isCompact() || compactDetail() === null) return;
    const pt = readPt(ev);
    if (pt && pt.x <= 36) {
      stopSlideAnim();
      edgeSwipe = { startX: pt.x, startY: pt.y, active: false };
    } else {
      edgeSwipe = null;
    }
  };
  const onDetailPointerMove = (ev?: SwipeBackEvent) => {
    if (!edgeSwipe) return;
    const pt = readPt(ev);
    if (!pt) return;
    const dx = pt.x - edgeSwipe.startX;
    const dy = pt.y - edgeSwipe.startY;
    if (!edgeSwipe.active) {
      if (dx > 10 && Math.abs(dx) > Math.abs(dy) * 1.2) {
        edgeSwipe.active = true;
      } else if (Math.abs(dy) > 14) {
        edgeSwipe = null;
        return;
      }
    }
    if (edgeSwipe.active) {
      const w = Math.max(240, vp.width());
      const progress = Math.max(0, Math.min(1, 1 - dx / w));
      slideProgress.set(progress);
    }
  };
  const onDetailPointerUp = () => {
    if (!edgeSwipe) return;
    const wasActive = edgeSwipe.active;
    edgeSwipe = null;
    if (!wasActive) return;
    if (slideProgress() < 0.72) {
      popCompactSection();
    } else {
      animateSlideTo(1, 160);
    }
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

  const refreshThemeCatalog = async () => {
    const list = await loadThemeCatalog();
    themeCatalog.set(list);
  };

  const syncBackdrop = async (p: SystemPrefs) => {
    const tok = resolveTokens(p);
    const cornerRadius = tok["--win-radius"] ?? WIN_CORNER_R;
    if (tok["--is-glass"]) {
      await host
        .call("ewok.window.setBackdrop", {
          style: tok["--backdrop-style"],
          radius: tok["--backdrop-radius"],
          tint: tok["--backdrop-tint"],
          cornerRadius,
        })
        .catch(() => {});
    } else {
      await host
        .call("ewok.window.setBackdrop", {
          style: "none",
          radius: 0,
          tint: 0,
          cornerRadius,
        })
        .catch(() => {});
    }
  };

  const applyPrefs = async (patch: Partial<SystemPrefs>, label = "Applied") => {
    const prev = prefs();
    const next: SystemPrefs = { ...prev, ...patch };
    if (patch.theme !== undefined && patch.theme !== prev.theme) {
      const prevShell = getResolvedTheme(prev.theme)?.shell;
      const resolvedNext = await fetchResolvedTheme(next.theme, next);
      const nextShell = resolvedNext?.shell;
      const prevThemeWp =
        prevShell?.wallpaper || (prev.theme === "windows-11-dark" ? "win11-bloom" : "");
      const nextThemeWp =
        nextShell?.wallpaper || (next.theme === "windows-11-dark" ? "win11-bloom" : "");
      const nextDesktopTitleHidden =
        nextShell?.desktopTitle === "hidden" || next.theme === "windows-11-dark";
      const prevDesktopTitleHidden =
        prevShell?.desktopTitle === "hidden" || prev.theme === "windows-11-dark";

      // Apply a theme's bundled wallpaper/title defaults ONLY at theme-switch time,
      // so the user stays free to pick any Background or title toggle afterwards.
      if (patch.wallpaperPreset === undefined) {
        if (nextThemeWp) {
          next.wallpaperPreset = nextThemeWp;
        } else if (prevThemeWp && prev.wallpaperPreset === prevThemeWp) {
          next.wallpaperPreset = "starwars";
        }
      }
      if (patch.showDesktopTitle === undefined) {
        if (nextDesktopTitleHidden) {
          next.showDesktopTitle = false;
        } else if (prevDesktopTitleHidden && !prev.showDesktopTitle) {
          next.showDesktopTitle = true;
        }
      }
    }
    const prevTok = resolveTokens(prev);
    const nextTok = resolveTokens(next);
    const backdropChanged =
      patch.theme !== undefined ||
      patch.glassStyle !== undefined ||
      patch.glassRadius !== undefined ||
      patch.glassTint !== undefined;
    const enteringGlass = !prevTok["--is-glass"] && nextTok["--is-glass"];
    const leavingGlass = prevTok["--is-glass"] && !nextTok["--is-glass"];

    const themeTouched =
      patch.theme !== undefined || patch.accent !== undefined || patch.arTint !== undefined;
    const scheme = nextTok["--is-light"] ? "light" : "dark";
    const broadcastPayload: Record<string, unknown> = {
      ...next,
      ...(themeTouched ? { colorScheme: scheme } : {}),
    };

    if (backdropChanged && enteringGlass) {
      await syncBackdrop(next);
      prefs.set(next);
    } else {
      prefs.set(next);
      if (backdropChanged && !leavingGlass) {
        await syncBackdrop(next);
      }
    }
    flashStatus(label);

    if (themeTouched) {
      const themePayload: Record<string, unknown> = {
        version: 1,
        theme: next.theme,
        accent: next.accent,
        arTint: next.arTint,
      };
      if (nextTok["--is-pixel"]) {
        themePayload.arColor = next.arTint;
      }
      await writeJson("/etc/desk/theme.json", themePayload);
    }
    if (Object.keys(patch).length > 0) {
      await writeJson("/etc/desk/settings.json", next);
      // Single atomic broadcast + theme RPC via `--shell` (avoids duplicate
      // `theme.set` reloads and concurrent `/tmp` writes across processes).
      await host.call("ewok.settings.broadcast", broadcastPayload).catch(() => {});
    }
    if (leavingGlass) {
      await syncBackdrop(next);
    }
  };

  const installCustomTheme = async (
    req: { json?: string; path?: string },
  ): Promise<{ ok: boolean; id?: string; errors?: string[]; warnings?: string[] }> => {
    try {
      const res = (await host.call("ewok.theme.install", req)) as {
        ok?: boolean;
        id?: string;
        errors?: string[];
        warnings?: string[];
      } | null;
      if (res?.ok && res.id) {
        await refreshThemeCatalog();
        const resolved = await fetchResolvedTheme(res.id, prefs());
        const nextAccent = resolved?.meta?.accent ?? prefs().accent;
        await applyPrefs(
          { theme: res.id, accent: nextAccent },
          `Installed: ${resolved?.meta?.label ?? res.id}`,
        );
        return { ok: true, id: res.id, warnings: res.warnings };
      }
      return {
        ok: false,
        errors: res?.errors?.length ? res.errors : ["Theme install failed"],
        warnings: res?.warnings,
      };
    } catch (e) {
      return { ok: false, errors: [String(e)] };
    }
  };

  const uninstallCustomTheme = async (
    id: string,
  ): Promise<{ ok: boolean; error?: string }> => {
    try {
      const res = (await host.call("ewok.theme.uninstall", { id })) as {
        ok?: boolean;
        error?: string;
      } | null;
      if (res?.ok) {
        evictResolvedTheme(id);
        await refreshThemeCatalog();
        if (prefs().theme === id) {
          await applyPrefs({ theme: "macos-dark", accent: "#0a84ff" }, "Removed theme");
        } else {
          flashStatus(`Removed: ${id}`);
        }
        return { ok: true };
      }
      const err = res?.error || "Cannot remove theme";
      flashStatus(err);
      return { ok: false, error: err };
    } catch (e) {
      const err = String(e);
      flashStatus(err);
      return { ok: false, error: err };
    }
  };

  const selectResolution = async (width: number, height: number) => {
    const id = `${width}x${height}`;
    switchingRes.set(id);
    flashStatus(`Switching to ${width} × ${height}…`);
    try {
      const res = (await host.call("ewok.display.setMode", { width, height })) as {
        ok?: boolean;
        error?: string;
        width?: number;
        height?: number;
        physicalWidth?: number;
        physicalHeight?: number;
        scale?: number;
      };
      if (res?.ok) {
        displayInfo.set({
          ...displayInfo(),
          width: res.width ?? width,
          height: res.height ?? height,
          physicalWidth: res.physicalWidth ?? width,
          physicalHeight: res.physicalHeight ?? height,
          scale: res.scale ?? displayInfo().scale ?? 1,
        });
        await writeJson("/etc/display.json", { width, height });
        flashStatus(`Display: ${width} × ${height}`);
      } else {
        flashStatus(res?.error ? `Mode failed: ${res.error}` : "Mode switch failed");
      }
    } catch {
      flashStatus("Mode switch unavailable");
    } finally {
      switchingRes.set(null);
    }
  };

  const selectFont = async (name: string) => {
    const next: FontsConfig = {
      ...(fontsCfg().families ? fontsCfg() : { version: 1 }),
      default: name,
    };
    fontsCfg.set(next);
    await writeJson("/etc/desk/fonts.json", next);
    flashStatus(`Font: ${name} (new apps)`);
  };

  const switchShellMode = async (mode: "desktop" | "mobile") => {
    if (switchingShell()) return;
    const target = mode === "mobile" ? "/apps/desktop-mobile" : "/apps/desktop";
    switchingShell.set(true);
    flashStatus(mode === "mobile" ? "Switching to Mobile / Pad…" : "Switching to Desktop…");
    try {
      const res = (await host.call("ewok.session.switchShell", { mode, shell: target })) as {
        ok?: boolean;
        mode?: string;
        error?: string;
      };
      if (res?.ok) {
        shellMode.set(mode);
        flashStatus(mode === "mobile" ? "Mobile / Pad mode active" : "Desktop mode active");
      } else {
        flashStatus(res?.error ? `Switch failed: ${res.error}` : "Switch failed");
      }
    } catch {
      flashStatus("Shell switch unavailable");
    } finally {
      switchingShell.set(false);
    }
  };

  const launchApp = async (path: string, args: string[]) => {
    flashStatus(`Launching ${path.split("/").pop()}…`);
    await host.call("ewok.sys.launch", { path, args }).catch(() => {});
  };

  host.on("ewok.session.changed", (ev: unknown) => {
    const data = ev as { mode?: string } | null;
    if (data?.mode === "desktop" || data?.mode === "mobile") {
      shellMode.set(data.mode);
    }
  });

  host.on("ewok.theme.catalogChanged", () => {
    void refreshThemeCatalog();
  });

  // Sync external changes (e.g. Wi-Fi / Bluetooth / Theme toggled from Control Center).
  host.on("ewok.settings.changed", (ev: unknown) => {
    const data = ev as (Partial<SystemPrefs> & { resolvedTheme?: unknown }) | null;
    if (!data || typeof data !== "object") return;
    if (data.resolvedTheme) {
      registerResolvedTheme(data.resolvedTheme);
    }
    const prev = prefs();
    const { resolvedTheme: _ignored, ...clean } = data;
    const next: SystemPrefs = { ...prev, ...clean };
    const prevTok = resolveTokens(prev);
    const nextTok = resolveTokens(next);
    const backdropChanged =
      next.theme !== prev.theme ||
      next.glassStyle !== prev.glassStyle ||
      next.glassRadius !== prev.glassRadius ||
      next.glassTint !== prev.glassTint;
    const enteringGlass = !prevTok["--is-glass"] && nextTok["--is-glass"];
    if (backdropChanged && enteringGlass) {
      void syncBackdrop(next).then(() => prefs.set(next));
    } else {
      prefs.set(next);
      if (backdropChanged) {
        void syncBackdrop(next);
      }
    }
  });

  setTimeout(() => {
    void (async () => {
      await ensureSelfWinId();
      const [savedSettings, liveSettings, liveThemeRes, shellCfg, themeFile, disp, gpu, fonts, sess, catalog] =
        await Promise.all([
          readJson<Partial<SystemPrefs>>("/etc/desk/settings.json"),
          readJson<Partial<SystemPrefs>>("/tmp/desk-settings.json"),
          host.call("ewok.fs.read", { path: "/tmp/desk-theme.txt" }).catch(() => null) as Promise<{
            ok?: boolean;
            text?: string;
          } | null>,
          readJson<{ desktop?: { title?: string; subtitle?: string } }>("/etc/desk/shell.json"),
          readJson<{ theme?: string }>("/etc/desk/theme.json"),
          host.call("ewok.display.info", {}).catch(() => null) as Promise<DisplayInfo | null>,
          host.call("ewok.gpu.info", {}).catch(() => null) as Promise<GpuInfo | null>,
          readJson<FontsConfig>("/etc/desk/fonts.json"),
          host.call("ewok.session.info", {}).catch(() => null) as Promise<{
            ok?: boolean;
            mode?: string;
          } | null>,
          loadThemeCatalog(),
        ]);
      themeCatalog.set(catalog);
      const liveTheme = liveThemeRes?.ok && typeof liveThemeRes.text === "string"
        ? liveThemeRes.text.trim()
        : "";
      const loaded: SystemPrefs = {
        ...DEFAULT_PREFS,
        ...(shellCfg?.desktop?.title ? { desktopTitle: shellCfg.desktop.title } : {}),
        ...(typeof shellCfg?.desktop?.subtitle === "string"
          ? { desktopSubtitle: shellCfg.desktop.subtitle }
          : {}),
        ...(themeFile?.theme ? { theme: themeFile.theme } : {}),
        ...(savedSettings ?? {}),
        ...(liveSettings ?? {}),
        ...(liveTheme ? { theme: liveTheme } : {}),
      };
      await fetchResolvedTheme(loaded.theme, loaded);
      if (resolveTokens(loaded)["--is-glass"]) {
        await syncBackdrop(loaded);
        prefs.set(loaded);
      } else {
        prefs.set(loaded);
        await syncBackdrop(loaded);
      }
      if (disp) displayInfo.set(disp);
      if (gpu) gpuInfo.set(gpu);
      if (fonts) fontsCfg.set(fonts);
      if (sess?.mode === "desktop" || sess?.mode === "mobile") {
        shellMode.set(sess.mode);
      }
      void refreshConnectivity();
    })();
  }, 30);

  const ui = () => paletteFor(prefs().theme, prefs().accent, prefs().glassTint);
  const isCompact = () => vp.width() < 680;
  const sidebarW = () => (vp.width() < 920 ? 194 : 210);

  const summaryFor = (id: SectionId): string => {
    const p = prefs();
    if (id === "wifi") {
      const w = liveWifi();
      const n = liveNet();
      if (w.available) return w.connected ? w.ssid : w.state || "Off";
      return n.connected ? n.ip || "Ethernet" : "Offline";
    }
    if (id === "bluetooth") {
      const b = liveBt();
      if (!b.available) return "Unavailable";
      return b.powered ? "On" : "Off";
    }
    if (id === "appearance") return themeCatalog().find((t) => t.id === p.theme)?.label ?? p.theme;
    if (id === "wallpaper") return wallpaperById(p.wallpaperPreset)?.label ?? "Photo";
    if (id === "dock") return shellMode() === "desktop" ? "Desktop" : "Mobile";
    if (id === "display") {
      const d = displayInfo();
      const w = d.physicalWidth ?? d.width;
      const h = d.physicalHeight ?? d.height;
      return w && h ? `${w}×${h}` : "";
    }
    if (id === "about") return "EwokOS 1.3";
    return "";
  };

  const renderDetailContent = (curSection: SectionId) => {
    if (curSection === "wallpaper") {
      return (
        <WallpaperPane
          ui={ui}
          p={prefs}
          compact={isCompact}
          onApply={(patch, label) => void applyPrefs(patch, label)}
          onReset={() => void applyPrefs(DEFAULT_PREFS, "Reset to defaults")}
        />
      );
    }
    return () => {
      const p = prefs();
      const curUi = ui();
      const compact = isCompact();
      if (curSection === "wifi") {
        return (
          <WifiPane
            ui={curUi}
            p={p}
            compact={compact}
            onApply={(patch, label) => void applyPrefs(patch, label)}
          />
        );
      }
      if (curSection === "bluetooth") {
        return (
          <BluetoothPane
            ui={curUi}
            p={p}
            compact={compact}
            onApply={(patch, label) => void applyPrefs(patch, label)}
          />
        );
      }
      if (curSection === "appearance") {
        return (
          <AppearancePane
            ui={curUi}
            p={p}
            compact={compact}
            themes={themeCatalog()}
            onApply={(patch, label) => void applyPrefs(patch, label)}
            onInstallTheme={installCustomTheme}
            onUninstallTheme={uninstallCustomTheme}
            onReset={() => void applyPrefs(DEFAULT_PREFS, "Reset to defaults")}
          />
        );
      }
      if (curSection === "dock") {
        return (
          <DockPane
            ui={curUi}
            p={p}
            compact={compact}
            shellMode={shellMode()}
            switchingShell={switchingShell()}
            onSwitchShell={(mode) => void switchShellMode(mode)}
            onApply={(patch, label) => void applyPrefs(patch, label)}
            onReset={() => void applyPrefs(DEFAULT_PREFS, "Reset to defaults")}
          />
        );
      }
      if (curSection === "display") {
        return (
          <DisplayPane
            ui={curUi}
            display={displayInfo()}
            gpu={gpuInfo()}
            fonts={fontsCfg()}
            switchingRes={switchingRes()}
            onSelectResolution={(w, h) => void selectResolution(w, h)}
            onSelectFont={(name) => void selectFont(name)}
          />
        );
      }
      if (curSection === "keyboard") {
        return <KeyboardPane ui={curUi} onStatus={flashStatus} />;
      }
      if (curSection === "about") {
        return (
          <AboutPane
            ui={curUi}
            display={displayInfo()}
            gpu={gpuInfo()}
            shellMode={shellMode()}
            compact={compact}
          />
        );
      }
      return <GeneralPane ui={curUi} onLaunch={(path, args) => void launchApp(path, args)} />;
    };
  };

  return (
    <View
      onLayout={vp.onLayout}
      style={{ flex: 1, width: "100%", height: "100%", flexDirection: "column" }}
    >
      <View
        style={{
          flex: 1,
          width: "100%",
          height: "100%",
          backgroundColor: ui().bg,
          flexDirection: "column",
          overflow: "hidden",
        }}
      >
        {/* Compact iPhone / Narrow Mode: Authentic iOS Grouped List + Slide-In Drill-Down */}
        <If when={isCompact()}>
          <View
            style={{
              flex: 1,
              width: "100%",
              position: "relative",
              overflow: "hidden",
            }}
            onMouseMove={(ev?: SwipeBackEvent) => onDetailPointerMove(ev)}
            onMouseUp={() => onDetailPointerUp()}
          >
            {/* Layer 1: Root iOS Settings Grouped List */}
            <View
              style={{
                position: "absolute",
                top: 0,
                left: 0,
                right: 0,
                bottom: 0,
                backgroundColor: ui().bg,
                opacity: slideProgress() >= 0.999 ? 0 : 1,
                pointerEvents: compactDetail() !== null ? "none" : "auto",
                transform: [{ translateX: Math.round(-slideProgress() * vp.width() * 0.28) }],
              }}
            >
              <Scroll scrollbar={false} style={{ flex: 1 }} contentStyle={{ padding: 16, gap: 20 }}>
                <View style={{ paddingTop: 6, paddingHorizontal: 4, gap: 2 }}>
                  <Text style={{ fontSize: 30, fontWeight: "700", color: ui().text }}>
                    Settings
                  </Text>
                </View>

                {SECTION_GROUPS.map((group) => (
                  <View
                    key={group.id}
                    style={{
                      backgroundColor: ui().card,
                      borderRadius: 13,
                      borderWidth: 1,
                      borderColor: ui().hairline,
                      overflow: "hidden",
                    }}
                  >
                    {group.items.map((item, idx) => (
                      <Button
                        key={item.id}
                        onPress={() => pushCompactSection(item.id)}
                        hoverStyle={{ backgroundColor: ui().rowHover }}
                        style={{
                          minHeight: 50,
                          paddingHorizontal: 14,
                          paddingVertical: 10,
                          flexDirection: "row",
                          alignItems: "center",
                          justifyContent: "space-between",
                          borderBottomWidth: idx < group.items.length - 1 ? 1 : 0,
                          borderColor: ui().hairline,
                          backgroundColor: "transparent",
                          gap: 12,
                        }}
                      >
                        <View style={{ flexDirection: "row", alignItems: "center", gap: 12, flex: 1, minWidth: 0 }}>
                          <Image
                            src={
                              ui().isPixel
                                ? NAV_ICONS_GREEN[item.id]
                                : ui().isFluent
                                  ? NAV_ICONS_FLUENT[item.id]
                                  : NAV_ICONS[item.id]
                            }
                            style={{ width: ui().isFluent ? 22 : 28, height: ui().isFluent ? 22 : 28, flexShrink: 0 }}
                          />
                          <Text
                            numberOfLines={1}
                            style={{ fontSize: 16, fontWeight: "400", color: ui().text }}
                          >
                            {ui().isFluent ? FLUENT_SECTION_TITLES[item.id] : item.label}
                          </Text>
                        </View>
                        <View style={{ flexDirection: "row", alignItems: "center", gap: 6, flexShrink: 0 }}>
                          {() => {
                            const val = summaryFor(item.id);
                            return val ? (
                              <Text
                                numberOfLines={1}
                                style={{ fontSize: 14, color: ui().secondary }}
                              >
                                {val}
                              </Text>
                            ) : null;
                          }}
                          <Text style={{ fontSize: 18, fontWeight: "500", color: ui().muted }}>
                            ›
                          </Text>
                        </View>
                      </Button>
                    ))}
                  </View>
                ))}

                <Text
                  style={{
                    fontSize: 12,
                    color: ui().muted,
                    textAlign: "center",
                    paddingBottom: 12,
                  }}
                >
                  EwokOS · Desk v1.3
                </Text>
              </Scroll>
            </View>

            {/* Layer 2: Pushed Secondary Detail Screen (slides in from right) */}
            <If when={compactDetail() !== null}>
              <View
                style={{
                  position: "absolute",
                  top: 0,
                  left: 0,
                  right: 0,
                  bottom: 0,
                  backgroundColor: ui().bg,
                  flexDirection: "column",
                  boxShadow: "-8 0 24 rgba(0, 0, 0, 0.35)",
                  transform: [{ translateX: Math.round((1 - slideProgress()) * vp.width()) }],
                }}
                onPressDown={(ev?: SwipeBackEvent) => onDetailPointerDown(ev)}
                onPressUp={() => onDetailPointerUp()}
              >
                {/* iOS Navigation Bar with ‹ Settings back button */}
                <View
                  style={{
                    height: 50,
                    paddingHorizontal: 10,
                    backgroundColor: ui().sidebar,
                    borderBottomWidth: 1,
                    borderColor: ui().hairline,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                  }}
                >
                  <Button
                    onPress={popCompactSection}
                    hoverStyle={{ backgroundColor: ui().rowHover }}
                    style={{
                      height: 36,
                      paddingHorizontal: 8,
                      borderRadius: 8,
                      backgroundColor: "transparent",
                      flexDirection: "row",
                      alignItems: "center",
                      gap: 4,
                    }}
                  >
                    <Text style={{ fontSize: 22, fontWeight: "500", color: ui().accent }}>‹</Text>
                    <Text style={{ fontSize: 16, fontWeight: "500", color: ui().accent }}>
                      Settings
                    </Text>
                  </Button>
                  <Text
                    numberOfLines={1}
                    style={{
                      flex: 1,
                      minWidth: 0,
                      textAlign: "center",
                      fontSize: 16,
                      fontWeight: "600",
                      color: ui().text,
                    }}
                  >
                    {() => {
                      const id = compactDetail() ?? section();
                      return ui().isFluent
                        ? (FLUENT_SECTION_TITLES[id] ?? "Settings")
                        : (SECTIONS.find((s) => s.id === id)?.label ?? "Settings");
                    }}
                  </Text>
                  <View style={{ width: 82 }} />
                </View>

                <Scroll scrollbar={false} style={{ flex: 1 }} contentStyle={{ padding: 14 }}>
                  {() => renderDetailContent(compactDetail() ?? section())}
                </Scroll>

                {/* Subtle Bottom Status Strip */}
                <View
                  style={{
                    height: 34,
                    paddingHorizontal: 14,
                    borderTopWidth: 1,
                    borderColor: ui().hairline,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                  }}
                >
                  <Text numberOfLines={1} style={{ fontSize: 12, color: ui().muted }}>
                    {() => {
                      const curUi = ui();
                      const p = prefs();
                      const activeTitle =
                        SECTIONS.find((s) => s.id === (compactDetail() ?? section()))?.label ??
                        "Settings";
                      return curUi.isPixel
                        ? `${activeTitle} · AR HUD (${(p.arTint ?? "#00FF00").toUpperCase()})`
                        : `${activeTitle} · Saved to /etc/desk/`;
                    }}
                  </Text>
                  {() => {
                    const msg = statusMsg();
                    return msg ? (
                      <Text style={{ fontSize: 12, fontWeight: "600", color: ui().accent }}>
                        {msg}
                      </Text>
                    ) : null;
                  }}
                </View>
              </View>
            </If>
          </View>
        </If>

        {/* Wide iPad / Desktop Mode: Grouped Sidebar + Scrollable Detail Split View */}
        <If when={!isCompact()}>
          <View style={{ flex: 1, flexDirection: "row", overflow: "hidden" }}>
            <View
              style={{
                width: sidebarW(),
                height: "100%",
                backgroundColor: ui().sidebar,
                borderRightWidth: ui().isFluent ? 0 : 1,
                borderColor: ui().hairline,
                paddingVertical: 14,
                paddingHorizontal: 10,
                flexDirection: "column",
                justifyContent: "space-between",
              }}
            >
              <Scroll scrollbar={false} style={{ flex: 1 }}>
                <View style={{ flexDirection: "column", gap: 10 }}>
                  {ui().isFluent ? (
                    <View
                      style={{
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 10,
                        paddingHorizontal: 10,
                        paddingBottom: 6,
                      }}
                    >
                      <View
                        style={{
                          width: 30,
                          height: 30,
                          borderRadius: 15,
                          backgroundColor: ui().accent,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        <Text style={{ fontSize: 13, fontWeight: "700", color: ui().onAccent }}>
                          E
                        </Text>
                      </View>
                      <View style={{ flex: 1, minWidth: 0 }}>
                        <Text numberOfLines={1} style={{ fontSize: 13, fontWeight: "600", color: ui().text }}>
                          EwokOS User
                        </Text>
                        <Text numberOfLines={1} style={{ fontSize: 11, color: ui().muted }}>
                          Local Account
                        </Text>
                      </View>
                    </View>
                  ) : (
                    <Text
                      style={{
                        fontSize: 12,
                        fontWeight: "600",
                        color: ui().muted,
                        paddingHorizontal: 10,
                      }}
                    >
                      SYSTEM SETTINGS
                    </Text>
                  )}

                  <View style={{ flexDirection: "column", gap: 3 }}>
                    {SECTIONS.map((s) => {
                      const active = section() === s.id;
                      const fl = ui().isFluent;
                      return (
                        <Button
                          key={s.id}
                          onPress={() => section.set(s.id)}
                          hoverStyle={{
                            backgroundColor: active
                              ? fl
                                ? "#FFFFFF14"
                                : ui().accent
                              : ui().rowHover,
                          }}
                          style={{
                            position: "relative",
                            height: 36,
                            paddingLeft: fl ? 12 : 10,
                            paddingRight: 10,
                            borderRadius: fl ? 4 : 8,
                            backgroundColor: active
                              ? fl
                                ? "#FFFFFF10"
                                : ui().accent
                              : "transparent",
                            flexDirection: "row",
                            alignItems: "center",
                            gap: 10,
                          }}
                        >
                          {fl && active ? (
                            <View
                              style={{
                                position: "absolute",
                                left: 0,
                                top: 10,
                                width: 3,
                                height: 16,
                                borderRadius: 1.5,
                                backgroundColor: ui().accent,
                              }}
                            />
                          ) : null}
                          <Image
                            src={
                              ui().isPixel
                                ? NAV_ICONS_GREEN[s.id]
                                : fl
                                  ? NAV_ICONS_FLUENT[s.id]
                                  : NAV_ICONS[s.id]
                            }
                            style={{ width: fl ? 19 : 22, height: fl ? 19 : 22 }}
                          />
                          <Text
                            numberOfLines={1}
                            style={{
                              fontSize: 14,
                              fontWeight: active ? "600" : "400",
                              color: active && !fl ? ui().onAccent : ui().text,
                            }}
                          >
                            {fl ? FLUENT_SECTION_TITLES[s.id] : s.label}
                          </Text>
                        </Button>
                      );
                    })}
                  </View>
                </View>
              </Scroll>

              <Text style={{ fontSize: 12, color: ui().muted, paddingHorizontal: 12, paddingTop: 8 }}>
                {ui().isFluent ? "EwokOS · Fluent 2" : "EwokOS · Desk v1.3"}
              </Text>
            </View>

            {/* Right Responsive Detail Pane */}
            <View style={{ flex: 1, minWidth: 0, height: "100%", flexDirection: "column" }}>
              <Scroll scrollbar={false} style={{ flex: 1 }} contentStyle={{ padding: 20 }}>
                <If when={ui().isFluent}>
                  <Text
                    style={{
                      fontSize: 24,
                      fontWeight: "600",
                      color: ui().text,
                      paddingBottom: 14,
                    }}
                  >
                    {() => FLUENT_SECTION_TITLES[section()] ?? "Settings"}
                  </Text>
                </If>
                {() => renderDetailContent(section())}
              </Scroll>

              {/* Subtle Bottom Status Strip */}
              <View
                style={{
                  height: 36,
                  paddingHorizontal: 18,
                  borderTopWidth: 1,
                  borderColor: ui().hairline,
                  backgroundColor: ui().isGlass ? "#0B101C55" : "transparent",
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                }}
              >
                <Text style={{ fontSize: 12, color: ui().muted }}>
                  {() => {
                    const curUi = ui();
                    const p = prefs();
                    const activeTitle = curUi.isFluent
                      ? (FLUENT_SECTION_TITLES[section()] ?? "Settings")
                      : (SECTIONS.find((s) => s.id === section())?.label ?? "Settings");
                    return curUi.isGlass
                      ? `${activeTitle} · PRISM GLASS (${p.glassStyle ?? "acrylic"}, ${p.glassRadius ?? 18}px blur)`
                      : curUi.isPixel
                        ? `${activeTitle} · AR HUD (${(p.arTint ?? "#00FF00").toUpperCase()})`
                        : `${activeTitle} · Saved to /etc/desk/`;
                  }}
                </Text>
                {() => {
                  const msg = statusMsg();
                  return msg ? (
                    <Text style={{ fontSize: 12, fontWeight: "600", color: ui().accent }}>
                      {msg}
                    </Text>
                  ) : null;
                }}
              </View>
            </View>
          </View>
        </If>
      </View>
    </View>
  );
}

mount(() => (
  <Window
    id="main"
    title="System Settings"
    transparent
    defaultSize={{ width: 820, height: 520 }}
    minSize={{ width: 320, height: 420 }}
  >
    <App />
  </Window>
));
