// Music — Apple Music–inspired macOS Audio Player for EwokOS Desktop
// Zero-latency reactive transport controls (permanently mounted controls + optimistic state)
// over Desk Protocol v1.1 Subsurface Swapchain + /dev/audio mixer.

import { effect, host, Image, mount, Scroll, signal, Text, View } from "nsh";
import { Button, Slider } from "nsh/base";
import { Window } from "nsh/desktop";
import { createResponsive } from "./shared/responsive";
import { setBackgroundKeepAlive, setupAppState } from "./shared/state";
import { createThemeStore, resolveTokens, type ThemeTokens } from "./shared/theme";

const svgUri = (body: string) =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none">${body}</svg>`,
  )}`;

const ICONS = {
  sidebar: svgUri(
    `<rect x="3" y="4.5" width="18" height="15" rx="2.5" stroke="#c8c8d0" stroke-width="1.7"/>` +
      `<line x1="9" y1="4.5" x2="9" y2="19.5" stroke="#c8c8d0" stroke-width="1.6"/>` +
      `<line x1="5.2" y1="8.8" x2="7.2" y2="8.8" stroke="#c8c8d0" stroke-width="1.5" stroke-linecap="round"/>` +
      `<line x1="5.2" y1="12" x2="7.2" y2="12" stroke="#c8c8d0" stroke-width="1.5" stroke-linecap="round"/>`,
  ),
  play: svgUri(
    `<path d="M8.4 5.6C8.4 4.88 9.18 4.42 9.8 4.8L19.2 10.6C19.8 10.97 19.8 11.83 19.2 12.2L9.8 18C9.18 18.38 8.4 17.92 8.4 17.2V5.6Z" fill="#121215"/>`,
  ),
  pause: svgUri(
    `<rect x="6.5" y="4.8" width="3.9" height="14.4" rx="1.4" fill="#121215"/>` +
      `<rect x="13.6" y="4.8" width="3.9" height="14.4" rx="1.4" fill="#121215"/>`,
  ),
  prev: svgUri(
    `<rect x="4.6" y="5.8" width="2.3" height="12.4" rx="1" fill="#f5f5f7"/>` +
      `<path d="M18.8 6.3C18.8 5.65 18.1 5.25 17.55 5.6L8.4 11.3C7.88 11.62 7.88 12.38 8.4 12.7L17.55 18.4C18.1 18.75 18.8 18.35 18.8 17.7V6.3Z" fill="#f5f5f7"/>`,
  ),
  next: svgUri(
    `<rect x="17.1" y="5.8" width="2.3" height="12.4" rx="1" fill="#f5f5f7"/>` +
      `<path d="M5.2 6.3C5.2 5.65 5.9 5.25 6.45 5.6L15.6 11.3C16.12 11.62 16.12 12.38 15.6 12.7L6.45 18.4C5.9 18.75 5.2 18.35 5.2 17.7V6.3Z" fill="#f5f5f7"/>`,
  ),
  volHigh: svgUri(
    `<path d="M4.5 9.6H8.2L12.8 5.8C13.3 5.4 14 5.75 14 6.4V17.6C14 18.25 13.3 18.6 12.8 18.2L8.2 14.4H4.5C3.95 14.4 3.5 13.95 3.5 13.4V10.6C3.5 10.05 3.95 9.6 4.5 9.6Z" fill="#c8c8d0"/>` +
      `<path d="M16.8 9.2C17.85 10.25 17.85 13.75 16.8 14.8" stroke="#c8c8d0" stroke-width="1.8" stroke-linecap="round"/>` +
      `<path d="M19.3 6.8C21.3 9.2 21.3 14.8 19.3 17.2" stroke="#c8c8d0" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  volLow: svgUri(
    `<path d="M4.5 9.6H8.2L12.8 5.8C13.3 5.4 14 5.75 14 6.4V17.6C14 18.25 13.3 18.6 12.8 18.2L8.2 14.4H4.5C3.95 14.4 3.5 13.95 3.5 13.4V10.6C3.5 10.05 3.95 9.6 4.5 9.6Z" fill="#c8c8d0"/>` +
      `<path d="M16.8 9.2C17.85 10.25 17.85 13.75 16.8 14.8" stroke="#c8c8d0" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  volMute: svgUri(
    `<path d="M4.5 9.6H8.2L12.8 5.8C13.3 5.4 14 5.75 14 6.4V17.6C14 18.25 13.3 18.6 12.8 18.2L8.2 14.4H4.5C3.95 14.4 3.5 13.95 3.5 13.4V10.6C3.5 10.05 3.95 9.6 4.5 9.6Z" fill="#8e8e98"/>` +
      `<line x1="16.5" y1="9.2" x2="21" y2="14.8" stroke="#ff5f57" stroke-width="1.9" stroke-linecap="round"/>` +
      `<line x1="21" y1="9.2" x2="16.5" y2="14.8" stroke="#ff5f57" stroke-width="1.9" stroke-linecap="round"/>`,
  ),
  waves: svgUri(
    `<rect x="4" y="10" width="2.6" height="4" rx="1.3" fill="#ffffff"/>` +
      `<rect x="8.4" y="6.5" width="2.6" height="11" rx="1.3" fill="#ffffff"/>` +
      `<rect x="12.8" y="4" width="2.6" height="16" rx="1.3" fill="#ffffff"/>` +
      `<rect x="17.2" y="8" width="2.6" height="8" rx="1.3" fill="#ffffff"/>`,
  ),
} as const;

interface MusicUi {
  isLight: boolean;
  bg: string;
  sidebar: string;
  bar: string;
  stage: string;
  surface: string;
  control: string;
  controlHover: string;
  controlActive: string;
  hoverSubtle: string;
  activeSubtle: string;
  hairline: string;
  text: string;
  secondary: string;
  muted: string;
  accent: string;
  onAccent: string;
  onAccentSub: string;
  onAccentBadgeBg: string;
  sliderTrack: string;
  sliderVol: string;
  playBg: string;
  playBgHover: string;
  playBgActive: string;
  playIcon: string;
  icon: string;
  badgeBg: string;
}

function musicUiFromTokens(t: ThemeTokens): MusicUi {
  const light = t["--is-light"];
  const mono = t["--is-pixel"];
  return {
    isLight: light,
    bg: t["--bg-window"],
    sidebar: t["--bg-sidebar"],
    bar: t["--bg-titlebar"],
    stage: t["--bg-stage"],
    surface: t["--bg-surface"],
    control: t["--bg-control"],
    controlHover: t["--bg-control-hover"],
    controlActive: mono ? "#00FF4130" : light ? "#00000024" : "#ffffff2e",
    hoverSubtle: t["--bg-hover"],
    activeSubtle: mono ? "#00FF4124" : light ? "#00000018" : "#ffffff24",
    hairline: t["--border-hairline"],
    text: t["--text-primary"],
    secondary: t["--text-secondary"],
    muted: t["--text-muted"],
    accent: t["--color-accent"],
    onAccent: t["--text-on-accent"],
    onAccentSub: mono ? "#020A04CC" : "#ffffffcc",
    onAccentBadgeBg: mono ? "#020A0426" : "#ffffff26",
    sliderTrack: mono ? "#00FF4124" : light ? "#0000001c" : "#ffffff24",
    sliderVol: mono ? "#39FF6A" : light ? "#3a3a3c" : "#d1d1d6",
    playBg: mono ? "#00FF41" : light ? "#1d1d1f" : "#ffffff",
    playBgHover: mono ? "#39FF6A" : light ? "#333336" : "#ececf0",
    playBgActive: mono ? "#00CC36" : light ? "#48484c" : "#d1d1d8",
    playIcon: mono ? "#020A04" : light ? "#ffffff" : "#121215",
    icon: t["--color-icon"],
    badgeBg: mono ? "#00FF4118" : light ? "#0000000e" : "#ffffff12",
  };
}

const ui = signal<MusicUi>(musicUiFromTokens(resolveTokens({})));

interface TrackInfo {
  name: string;
  title: string;
  artist: string;
  path: string;
  size: number;
}

interface AudioStatus {
  ok?: boolean;
  playing?: boolean;
  mode?: number;
  volume?: number;
  positionMs?: number;
  durationMs?: number;
  sampleRate?: number;
  channels?: number;
  bitrateKbps?: number;
  fps?: number;
  soundDev?: boolean;
  path?: string;
}

const KNOWN_META: Record<string, { title: string; artist: string }> = {
  "01-Sleepy-Cat-Alejandro-Magana.mp3": { title: "Sleepy Cat", artist: "Alejandro Magana" },
  "02-Sweet-September-Arulo.mp3": { title: "Sweet September", artist: "Arulo" },
  "03-Lo-Fi-01-Lily-J.mp3": { title: "Lo-Fi 01", artist: "Lily J" },
  "04-Smooth-Meditation-Arulo.mp3": { title: "Smooth Meditation", artist: "Arulo" },
  "05-You-Got-Jazz-Diego-Nava.mp3": { title: "You Got Jazz", artist: "Diego Nava" },
  "06-Forest-Walk-Eugenio-Mininni.mp3": { title: "Forest Walk", artist: "Eugenio Mininni" },
  "07-Hazy-After-Hours-Alejandro-Magana.mp3": { title: "Hazy After Hours", artist: "Alejandro Magana" },
  "09-Cool-Vibes-Kevin-MacLeod.mp3": { title: "Cool Vibes", artist: "Kevin MacLeod" },
  "10-Dreamy-Flashback-Kevin-MacLeod.mp3": { title: "Dreamy Flashback", artist: "Kevin MacLeod" },
};

const MODES = [
  { id: 0, label: "Spectrum" },
  { id: 1, label: "Wave" },
  { id: 2, label: "Aurora" },
] as const;

function formatTime(ms: number): string {
  const total = Math.max(0, Math.floor(ms / 1000));
  const m = Math.floor(total / 60);
  const s = total % 60;
  return `${m}:${s < 10 ? "0" : ""}${s}`;
}

function prettyTrack(name: string, path: string, size: number): TrackInfo {
  const known = KNOWN_META[name];
  if (known) return { name, title: known.title, artist: known.artist, path, size };
  const clean = name.replace(/\.mp3$/i, "").replace(/^\d+[-_ ]*/, "").replace(/[-_]+/g, " ");
  return { name, title: clean || name, artist: "Local Audio", path, size };
}

const SIDEBAR_W = 216;
const TOP_H = 44;
const BOTTOM_H = 88;
const STAGE_PAD = 0;

function App() {
  const tracks = signal<TrackInfo[]>([]);
  const currentIdx = signal(0);
  const subId = signal<string | null>(null);
  const showSidebar = signal(true);
  const lastRectKey = signal("");
  let sidebarUserToggled = false;
  let initialStatusSynced = false;

  // Fine-grained atomic signals so 220ms status polling NEVER destroys/remounts buttons or sliders!
  const playing = signal(true);
  const visMode = signal(0);
  const volume = signal(85);
  const savedVol = signal(85);
  const positionMs = signal(0);
  const durationMs = signal(0);
  const sampleRate = signal(48000);
  const bitrateKbps = signal(192);
  const scrubVal = signal<number | null>(null);

  const lockUntil: Record<string, number> = {};
  const lockField = (field: string, ms = 450) => {
    lockUntil[field] = Date.now() + ms;
  };
  const isLocked = (field: string) => (lockUntil[field] ?? 0) > Date.now();

  const sendCmd = (cmd: string) => {
    const id = subId();
    if (!id) return;
    void host.call("ewok.subsurface.cmd", { id, cmd }).catch(() => {});
  };

  let lastVolSentAt = 0;
  let pendingVolTimer: ReturnType<typeof setTimeout> | null = null;
  const sendVolumeThrottled = (vol: number, immediate = false) => {
    const now = Date.now();
    if (immediate || now - lastVolSentAt >= 40) {
      if (pendingVolTimer) {
        clearTimeout(pendingVolTimer);
        pendingVolTimer = null;
      }
      lastVolSentAt = now;
      sendCmd(`volume ${vol}`);
    } else if (!pendingVolTimer) {
      pendingVolTimer = setTimeout(() => {
        pendingVolTimer = null;
        lastVolSentAt = Date.now();
        sendCmd(`volume ${volume()}`);
      }, 40);
    }
  };

  const computeStageRect = (w: number, h: number, sidebar: boolean) => {
    const compact = w < 740;
    const left = !compact && sidebar ? SIDEBAR_W : 0;
    const visible = !(compact && sidebar);
    const x = Math.round(left + STAGE_PAD);
    const y = Math.round(TOP_H + STAGE_PAD);
    const rw = Math.max(120, Math.round(w - left - STAGE_PAD * 2));
    const rh = Math.max(80, Math.round(h - TOP_H - BOTTOM_H - STAGE_PAD * 2));
    return { x, y, w: rw, h: rh, visible };
  };

  const syncSubsurfaceRect = (force = false) => {
    const id = subId();
    if (!id) return;
    const r = computeStageRect(vp.width(), vp.height(), showSidebar());
    const vis = r.visible ? 1 : 0;
    const key = `${r.x},${r.y},${r.w},${r.h},${vis}`;
    if (!force && key === lastRectKey()) return;
    lastRectKey.set(key);
    sendCmd(`rect ${r.x} ${r.y} ${r.w} ${r.h} ${vis}`);
  };

  const vp = createResponsive({
    defaultWidth: 820,
    defaultHeight: 520,
    onChange: (w) => {
      if (!sidebarUserToggled) {
        showSidebar.set(w >= 740);
      }
      syncSubsurfaceRect();
    },
  });

  const loadLibrary = async () => {
    try {
      const res = (await host.call("ewok.fs.list", { path: "/usr/media/audio" })) as {
        entries?: Array<{ name: string; kind: string; size?: number }>;
      };
      const items = (res?.entries ?? [])
        .filter((e) => e.kind === "file" && e.name.toLowerCase().endsWith(".mp3"))
        .sort((a, b) => a.name.localeCompare(b.name))
        .map((e) => prettyTrack(e.name, `/usr/media/audio/${e.name}`, e.size ?? 0));
      if (items.length > 0) {
        tracks.set(items);
        return items[0].path;
      }
    } catch {}
    return "/usr/media/audio/01-Sleepy-Cat.mp3";
  };

  const attachSubsurface = async (initialPath: string) => {
    for (let attempt = 0; attempt < 25; attempt++) {
      try {
        const r = computeStageRect(vp.width(), vp.height(), showSidebar());
        const att = (await host.call("ewok.subsurface.attach", {
          kind: "audio",
          x: r.x,
          y: r.y,
          width: r.w,
          height: r.h,
          media: initialPath,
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

  const selectTrack = (idx: number) => {
    const list = tracks();
    if (idx < 0 || idx >= list.length) return;
    currentIdx.set(idx);
    playing.set(true);
    positionMs.set(0);
    lockField("playing", 600);
    lockField("pos", 600);
    sendCmd(`load ${list[idx].path}`);
  };

  const togglePlay = () => {
    const next = !playing();
    playing.set(next);
    lockField("playing", 450);
    sendCmd(next ? "play" : "pause");
  };

  const stepTrack = (delta: number) => {
    const list = tracks();
    if (list.length === 0) return;
    selectTrack((currentIdx() + delta + list.length) % list.length);
  };

  const setMode = (id: number) => {
    if (visMode() === id) return;
    visMode.set(id);
    lockField("mode", 450);
    sendCmd(`mode ${id}`);
  };

  const seekToRatio = (ratio: number) => {
    const dur = durationMs();
    if (dur <= 0) return;
    const ms = Math.max(0, Math.min(dur, Math.round(dur * ratio)));
    positionMs.set(ms);
    lockField("pos", 500);
    sendCmd(`seek ${ms}`);
  };

  const setVolume = (vol: number, immediate = false) => {
    const next = Math.max(0, Math.min(100, Math.round(vol)));
    volume.set(next);
    if (next > 0) savedVol.set(next);
    lockField("vol", 500);
    sendVolumeThrottled(next, immediate);
  };

  const toggleMute = () => {
    const cur = volume();
    if (cur > 0) {
      savedVol.set(cur);
      volume.set(0);
      lockField("vol", 500);
      sendVolumeThrottled(0, true);
    } else {
      const restored = Math.max(25, savedVol());
      volume.set(restored);
      lockField("vol", 500);
      sendVolumeThrottled(restored, true);
    }
  };

  const toggleSidebar = () => {
    sidebarUserToggled = true;
    showSidebar.set(!showSidebar());
    syncSubsurfaceRect(true);
  };

  const sliderProgress = () => {
    const live = scrubVal();
    if (live !== null) return live;
    const dur = durationMs();
    return dur > 0 ? Math.min(1000, Math.round((positionMs() * 1000) / dur)) : 0;
  };

  const shownPosMs = () => {
    const live = scrubVal();
    const dur = durationMs();
    return live !== null && dur > 0 ? Math.round((dur * live) / 1000) : positionMs();
  };

  createThemeStore({
    syncBackdrop: true,
    onChange: (tok) => ui.set(musicUiFromTokens(tok)),
  });

  let restoredPaused = false;
  setupAppState<{ currentIdx?: number; visMode?: number; volume?: number; playing?: boolean }>({
    capture: () => ({
      currentIdx: currentIdx(),
      visMode: visMode(),
      volume: volume(),
      playing: playing(),
    }),
    restore: (st) => {
      if (typeof st.currentIdx === "number" && st.currentIdx >= 0) {
        currentIdx.set(Math.floor(st.currentIdx));
      }
      if (typeof st.visMode === "number" && st.visMode >= 0) {
        visMode.set(Math.floor(st.visMode));
      }
      if (typeof st.volume === "number" && st.volume >= 0 && st.volume <= 100) {
        volume.set(Math.round(st.volume));
      }
      if (st.playing === false) {
        playing.set(false);
        restoredPaused = true;
      }
    },
  });

  effect(() => {
    setBackgroundKeepAlive(playing());
  });

  setTimeout(() => {
    void (async () => {
      const firstPath = await loadLibrary();
      const list = tracks();
      const idx = Math.min(Math.max(0, currentIdx()), Math.max(0, list.length - 1));
      const initialPath = list[idx]?.path ?? firstPath;
      currentIdx.set(idx);
      await attachSubsurface(initialPath);
      if (visMode() !== 0) sendCmd(`mode ${visMode()}`);
      if (volume() !== 85) sendCmd(`vol ${volume()}`);
      if (restoredPaused) sendCmd("pause");
      syncSubsurfaceRect(true);
    })();
    setInterval(() => {
      const id = subId();
      if (!id) return;
      void (async () => {
        try {
          const st = (await host.call("ewok.subsurface.status", { id })) as AudioStatus;
          if (!st?.ok) return;
          if (!initialStatusSynced) {
            initialStatusSynced = true;
            syncSubsurfaceRect(true);
          }
          if (!isLocked("playing") && typeof st.playing === "boolean" && st.playing !== playing()) {
            playing.set(st.playing);
          }
          if (!isLocked("mode") && typeof st.mode === "number" && st.mode !== visMode()) {
            visMode.set(st.mode);
          }
          if (!isLocked("vol") && typeof st.volume === "number" && st.volume !== volume()) {
            volume.set(st.volume);
          }
          if (
            !isLocked("pos") &&
            scrubVal() === null &&
            typeof st.positionMs === "number" &&
            st.positionMs !== positionMs()
          ) {
            positionMs.set(st.positionMs);
          }
          if (typeof st.durationMs === "number" && st.durationMs !== durationMs()) {
            durationMs.set(st.durationMs);
          }
          if (typeof st.sampleRate === "number" && st.sampleRate > 0 && st.sampleRate !== sampleRate()) {
            sampleRate.set(st.sampleRate);
          }
          if (typeof st.bitrateKbps === "number" && st.bitrateKbps > 0 && st.bitrateKbps !== bitrateKbps()) {
            bitrateKbps.set(st.bitrateKbps);
          }
        } catch {}
      })();
    }, 220);
  }, 0);

  return (
    <View
      onLayout={vp.onLayout}
      style={{
        flex: 1,
        width: "100%",
        height: "100%",
        backgroundColor: ui().bg,
        flexDirection: "row",
      }}
    >
      {/* Left Library Sidebar (full-width sheet on compact phone when open) */}
      {() => {
        if (!showSidebar()) return null;
        const compact = vp.width() < 740;
        return (
          <View
            style={{
              width: compact ? undefined : SIDEBAR_W,
              flex: compact ? 1 : undefined,
              height: "100%",
              backgroundColor: ui().sidebar,
              borderRightWidth: compact ? 0 : 1,
              borderColor: ui().hairline,
              flexDirection: "column",
              paddingTop: 14,
              paddingBottom: 12,
              paddingHorizontal: 10,
            }}
          >
            <View
              style={{
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
                paddingHorizontal: 10,
                marginBottom: 8,
              }}
            >
              <Text style={{ fontSize: 13, fontWeight: "600", color: ui().muted }}>
                LIBRARY
              </Text>
              <View style={{ flexDirection: "row", alignItems: "center", gap: 8 }}>
                <Text style={{ fontSize: 13, color: ui().muted }}>
                  {() => `${tracks().length} Tracks`}
                </Text>
                {compact ? (
                  <Button
                    onPress={toggleSidebar}
                    style={{
                      paddingHorizontal: 10,
                      height: 28,
                      borderRadius: 7,
                      backgroundColor: ui().control,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Text style={{ fontSize: 12, fontWeight: "600", color: ui().text }}>Done</Text>
                  </Button>
                ) : null}
              </View>
            </View>

            <Scroll scrollbar={false} style={{ flex: 1 }}>
              <View style={{ flexDirection: "column", gap: 3 }}>
                {() =>
                  tracks().map((t, idx) => (
                    <Button
                      key={t.path}
                      onPress={() => {
                        selectTrack(idx);
                        if (compact) {
                          showSidebar.set(false);
                          syncSubsurfaceRect(true);
                        }
                      }}
                      hoverStyle={{
                        backgroundColor: idx === currentIdx() ? ui().accent : ui().hoverSubtle,
                      }}
                      activeStyle={{
                        backgroundColor: idx === currentIdx() ? ui().accent : ui().activeSubtle,
                        opacity: 0.86,
                      }}
                      style={{
                        paddingVertical: 8,
                        paddingHorizontal: 9,
                        borderRadius: 9,
                        backgroundColor: idx === currentIdx() ? ui().accent : "transparent",
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 10,
                      }}
                    >
                      <View
                        style={{
                          width: 28,
                          height: 28,
                          borderRadius: 7,
                          backgroundColor: idx === currentIdx() ? ui().onAccentBadgeBg : ui().badgeBg,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        {() =>
                          idx === currentIdx() && playing() ? (
                            <Image src={ICONS.waves} style={{ width: 15, height: 15, tintColor: ui().onAccent }} />
                          ) : (
                            <Text
                              style={{
                                fontSize: 13,
                                fontWeight: "600",
                                color: idx === currentIdx() ? ui().onAccent : ui().secondary,
                              }}
                            >
                              {`${idx + 1 < 10 ? "0" : ""}${idx + 1}`}
                            </Text>
                          )
                        }
                      </View>
                      <View style={{ flex: 1, flexDirection: "column", gap: 1 }}>
                        <Text
                          numberOfLines={1}
                          style={{
                            fontSize: 15,
                            fontWeight: idx === currentIdx() ? "600" : "500",
                            color: idx === currentIdx() ? ui().onAccent : ui().text,
                          }}
                        >
                          {t.title}
                        </Text>
                        <Text
                          numberOfLines={1}
                          style={{
                            fontSize: 13,
                            color: idx === currentIdx() ? ui().onAccentSub : ui().secondary,
                          }}
                        >
                          {t.artist}
                        </Text>
                      </View>
                    </Button>
                  ))
                }
              </View>
            </Scroll>

            {/* Subtle macOS Hardware Audio Output Footer */}
            <View
              style={{
                marginTop: 8,
                paddingTop: 10,
                paddingHorizontal: 10,
                borderTopWidth: 1,
                borderColor: ui().hairline,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
              }}
            >
              <Text style={{ fontSize: 13, color: ui().muted }}>Output</Text>
              <Text style={{ fontSize: 13, fontWeight: "500", color: ui().secondary }}>
                {() => `${Math.round(sampleRate() / 1000)} kHz · MP3`}
              </Text>
            </View>
          </View>
        );
      }}

      {/* Right Main Stage (hidden while compact full-width Library is open) */}
      {() => {
        if (vp.width() < 740 && showSidebar()) return null;
        const compactBar = vp.width() < 620;
        const narrowHeader = vp.width() < 520;
        return (
      <View style={{ flex: 1, minWidth: 0, height: "100%", flexDirection: "column" }}>
        {/* Unified Toolbar Header (50px) */}
        <View
          style={{
            height: TOP_H,
            paddingHorizontal: narrowHeader ? 10 : 16,
            backgroundColor: ui().bar,
            borderBottomWidth: 1,
            borderColor: ui().hairline,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
            gap: 8,
          }}
        >
          <View style={{ flex: 1, minWidth: 0, flexDirection: "row", alignItems: "center", gap: narrowHeader ? 8 : 12 }}>
            <Button
              onPress={toggleSidebar}
              hoverStyle={{ backgroundColor: ui().controlHover }}
              activeStyle={{ backgroundColor: ui().controlActive }}
              style={{
                width: 36,
                height: 32,
                borderRadius: 7,
                backgroundColor: showSidebar() ? ui().control : "transparent",
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Image src={ICONS.sidebar} style={{ width: 16, height: 16, tintColor: ui().icon }} />
            </Button>

            <View style={{ flex: 1, minWidth: 0, flexDirection: "row", alignItems: "center", gap: 6 }}>
              <Text numberOfLines={1} style={{ fontSize: narrowHeader ? 14 : 16, fontWeight: "600", color: ui().text }}>
                {() => tracks()[currentIdx()]?.title ?? "Music"}
              </Text>
              {!narrowHeader ? (
                <>
                  <Text style={{ fontSize: 14, color: ui().muted }}>·</Text>
                  <Text numberOfLines={1} style={{ fontSize: 14, color: ui().secondary }}>
                    {() => tracks()[currentIdx()]?.artist ?? "EwokOS Audio"}
                  </Text>
                </>
              ) : null}
            </View>
          </View>

          {/* Segmented Visualizer Mode Control */}
          <View
            style={{
              flexDirection: "row",
              alignItems: "center",
              backgroundColor: ui().surface,
              borderWidth: 1,
              borderColor: ui().hairline,
              borderRadius: 8,
              padding: 2,
              gap: 2,
            }}
          >
            {MODES.map((m) => (
              <Button
                key={m.id}
                onPress={() => setMode(m.id)}
                hoverStyle={{
                  backgroundColor: visMode() === m.id ? ui().controlHover : ui().hoverSubtle,
                }}
                activeStyle={{ backgroundColor: ui().controlActive }}
                style={{
                  height: 32,
                  paddingHorizontal: narrowHeader ? 8 : 14,
                  borderRadius: 7,
                  backgroundColor: visMode() === m.id ? ui().control : "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Text
                  style={{
                    fontSize: narrowHeader ? 11 : 13,
                    fontWeight: visMode() === m.id ? "600" : "500",
                    color: visMode() === m.id ? ui().text : ui().secondary,
                  }}
                >
                  {m.label}
                </Text>
              </Button>
            ))}
          </View>
        </View>

        {/* Edge-to-Edge Visualizer Stage */}
        <View style={{ flex: 1, backgroundColor: ui().stage }} />

        {/* Apple Music Transport & Scrubber Bar (100px) — ZERO remounting on status ticks */}
        <View
          style={{
            height: BOTTOM_H,
            paddingHorizontal: 22,
            paddingTop: 6,
            paddingBottom: 14,
            borderTopWidth: 1,
            borderColor: ui().hairline,
            backgroundColor: ui().bar,
            flexDirection: "column",
            justifyContent: "space-between",
          }}
        >
          {/* Timeline Scrubber (permanently mounted Slider) */}
          <View style={{ height: 26, flexDirection: "row", alignItems: "center", gap: 12 }}>
            <Text style={{ width: 56, fontSize: 13, color: ui().secondary }}>
              {() => formatTime(shownPosMs())}
            </Text>
            <View style={{ flex: 1, height: 22, justifyContent: "center" }}>
              <Slider
                value={sliderProgress()}
                min={0}
                max={1000}
                step={1}
                onChange={({ value }: { value: number }) => {
                  if (typeof value === "number") scrubVal.set(value);
                }}
                onChangeEnd={({ value }: { value: number }) => {
                  scrubVal.set(null);
                  if (typeof value === "number") seekToRatio(value / 1000);
                }}
                trackStyle={{ height: 20, justifyContent: "center" }}
                indicatorStyle={{ height: 4, borderRadius: 2, backgroundColor: ui().sliderTrack }}
                rangeStyle={{ height: 4, borderRadius: 2, backgroundColor: ui().accent }}
                thumbStyle={{
                  width: 12,
                  height: 12,
                  borderRadius: 6,
                  backgroundColor: "#ffffff",
                  borderWidth: 1,
                  borderColor: "#00000038",
                }}
              />
            </View>
            <Text style={{ width: 56, fontSize: 13, color: ui().secondary, textAlign: "right" }}>
              {() => formatTime(durationMs())}
            </Text>
          </View>

          {/* Balanced Transport Deck (drops redundant left summary on compact widths) */}
          <View
            style={{
              height: 44,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            {/* Left Now Playing Summary (hidden on compact screens so controls never clip) */}
            {!compactBar ? (
            <View style={{ width: 170, flexDirection: "row", alignItems: "center", gap: 8 }}>
              <View
                style={{
                  width: 30,
                  height: 30,
                  borderRadius: 7,
                  backgroundColor: ui().accent,
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image src={ICONS.waves} style={{ width: 15, height: 15, tintColor: ui().onAccent }} />
              </View>
              <View style={{ flex: 1, flexDirection: "column", gap: 1 }}>
                <Text numberOfLines={1} style={{ fontSize: 14, fontWeight: "600", color: ui().text }}>
                  {() => tracks()[currentIdx()]?.title ?? "Music"}
                </Text>
                <Text numberOfLines={1} style={{ fontSize: 12, color: ui().muted }}>
                  {() => `${bitrateKbps()} kbps · ${playing() ? "Playing" : "Paused"}`}
                </Text>
              </View>
            </View>
            ) : null}

            {/* Center Primary Playback Controls */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: compactBar ? 12 : 16 }}>
              <Button
                onPress={() => stepTrack(-1)}
                hoverStyle={{ backgroundColor: ui().hoverSubtle }}
                activeStyle={{ backgroundColor: ui().activeSubtle }}
                style={{
                  width: 36,
                  height: 36,
                  borderRadius: 18,
                  backgroundColor: "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image src={ICONS.prev} style={{ width: 17, height: 17, tintColor: ui().text }} />
              </Button>

              <Button
                onPress={togglePlay}
                hoverStyle={{ backgroundColor: ui().playBgHover }}
                activeStyle={{ backgroundColor: ui().playBgActive }}
                style={{
                  width: 42,
                  height: 42,
                  borderRadius: 21,
                  backgroundColor: ui().playBg,
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image
                  src={playing() ? ICONS.pause : ICONS.play}
                  style={{ width: 19, height: 19, tintColor: ui().playIcon }}
                />
              </Button>

              <Button
                onPress={() => stepTrack(1)}
                hoverStyle={{ backgroundColor: ui().hoverSubtle }}
                activeStyle={{ backgroundColor: ui().activeSubtle }}
                style={{
                  width: 36,
                  height: 36,
                  borderRadius: 18,
                  backgroundColor: "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image src={ICONS.next} style={{ width: 17, height: 17, tintColor: ui().text }} />
              </Button>
            </View>

            {/* Right Precision Volume Cluster */}
            <View style={{ width: compactBar ? 136 : 170, flexDirection: "row", alignItems: "center", gap: 6 }}>
              <Button
                onPress={toggleMute}
                hoverStyle={{ backgroundColor: ui().hoverSubtle }}
                activeStyle={{ backgroundColor: ui().activeSubtle }}
                style={{
                  width: 28,
                  height: 28,
                  borderRadius: 7,
                  backgroundColor: volume() <= 0 ? "#ff453a20" : "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image
                  src={volume() <= 0 ? ICONS.volMute : volume() < 50 ? ICONS.volLow : ICONS.volHigh}
                  style={{
                    width: 16,
                    height: 16,
                    tintColor: volume() <= 0 ? undefined : ui().icon,
                  }}
                />
              </Button>
              <View style={{ flex: 1, height: 20, justifyContent: "center" }}>
                <Slider
                  value={volume()}
                  min={0}
                  max={100}
                  step={1}
                  onChange={({ value }: { value: number }) => {
                    if (typeof value === "number") setVolume(value, false);
                  }}
                  onChangeEnd={({ value }: { value: number }) => {
                    if (typeof value === "number") setVolume(value, true);
                  }}
                  trackStyle={{ height: 20, justifyContent: "center" }}
                  indicatorStyle={{ height: 4, borderRadius: 2, backgroundColor: ui().sliderTrack }}
                  rangeStyle={{ height: 4, borderRadius: 2, backgroundColor: ui().sliderVol }}
                  thumbStyle={{
                    width: 12,
                    height: 12,
                    borderRadius: 6,
                    backgroundColor: "#ffffff",
                    borderWidth: 1,
                    borderColor: "#00000038",
                  }}
                />
              </View>
              <Text style={{ width: 46, fontSize: 13, color: ui().muted, textAlign: "right" }}>
                {() => `${volume()}%`}
              </Text>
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
  <Window id="main" transparent defaultSize={{ width: 820, height: 520 }}>
    {App}
  </Window>
));
