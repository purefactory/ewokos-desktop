// Music — Pure-NSH Responsive Audio Player for EwokOS Desktop
// Clean, quiet Apple Music–inspired dark interface over Desk Protocol v1.1 Subsurface + /dev/audio mixer.

import { host, Image, mount, Scroll, signal, Text, View } from "nsh";
import { Button, Slider } from "nsh/base";
import { Window } from "nsh/desktop";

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
  playDark: svgUri(
    `<path d="M8.5 5.8C8.5 5.1 9.25 4.65 9.85 5.02L19.1 10.72C19.68 11.08 19.68 11.92 19.1 12.28L9.85 17.98C9.25 18.35 8.5 17.9 8.5 17.2V5.8Z" fill="#121215"/>`,
  ),
  pauseDark: svgUri(
    `<rect x="6.5" y="5" width="3.8" height="14" rx="1.4" fill="#121215"/>` +
      `<rect x="13.7" y="5" width="3.8" height="14" rx="1.4" fill="#121215"/>`,
  ),
  prev: svgUri(
    `<rect x="4.5" y="6" width="2.4" height="12" rx="1" fill="#f5f5f7"/>` +
      `<path d="M18.8 6.4C18.8 5.75 18.1 5.35 17.55 5.7L8.4 11.3C7.88 11.62 7.88 12.38 8.4 12.7L17.55 18.3C18.1 18.65 18.8 18.25 18.8 17.6V6.4Z" fill="#f5f5f7"/>`,
  ),
  next: svgUri(
    `<rect x="17.1" y="6" width="2.4" height="12" rx="1" fill="#f5f5f7"/>` +
      `<path d="M5.2 6.4C5.2 5.75 5.9 5.35 6.45 5.7L15.6 11.3C16.12 11.62 16.12 12.38 15.6 12.7L6.45 18.3C5.9 18.65 5.2 18.25 5.2 17.6V6.4Z" fill="#f5f5f7"/>`,
  ),
  volHigh: svgUri(
    `<path d="M4.5 9.6H8.2L12.8 5.8C13.3 5.4 14 5.75 14 6.4V17.6C14 18.25 13.3 18.6 12.8 18.2L8.2 14.4H4.5C3.95 14.4 3.5 13.95 3.5 13.4V10.6C3.5 10.05 3.95 9.6 4.5 9.6Z" fill="#c8c8d0"/>` +
      `<path d="M16.8 9.2C17.85 10.25 17.85 13.75 16.8 14.8" stroke="#c8c8d0" stroke-width="1.8" stroke-linecap="round"/>` +
      `<path d="M19.3 6.8C21.3 9.2 21.3 14.8 19.3 17.2" stroke="#c8c8d0" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  volMute: svgUri(
    `<path d="M4.5 9.6H8.2L12.8 5.8C13.3 5.4 14 5.75 14 6.4V17.6C14 18.25 13.3 18.6 12.8 18.2L8.2 14.4H4.5C3.95 14.4 3.5 13.95 3.5 13.4V10.6C3.5 10.05 3.95 9.6 4.5 9.6Z" fill="#8e8e98"/>` +
      `<line x1="16.5" y1="9.2" x2="21" y2="14.8" stroke="#ff6961" stroke-width="1.9" stroke-linecap="round"/>` +
      `<line x1="21" y1="9.2" x2="16.5" y2="14.8" stroke="#ff6961" stroke-width="1.9" stroke-linecap="round"/>`,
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
  hoverSubtle: string;
  hairline: string;
  text: string;
  secondary: string;
  muted: string;
  accent: string;
  accentHover: string;
  sliderTrack: string;
  sliderVol: string;
  playBg: string;
  playBgHover: string;
  playIcon: string;
  icon: string;
}

function buildMusicUi(theme: string, accent?: string): MusicUi {
  const acc = accent && /^#[0-9a-fA-F]{6}$/.test(accent) ? accent : "#fa2d55";
  if (theme === "apple-light") {
    return {
      isLight: true,
      bg: "#ffffff",
      sidebar: "#f3f4f7",
      bar: "#f5f6f9",
      stage: "#101014",
      surface: "#e7e9ef",
      control: "#ffffff",
      controlHover: "#e2e5ed",
      hoverSubtle: "#0000000c",
      hairline: "#d8dce3",
      text: "#1d1d1f",
      secondary: "#515154",
      muted: "#7c7c82",
      accent: acc,
      accentHover: acc,
      sliderTrack: "#d1d5de",
      sliderVol: "#515154",
      playBg: "#1d1d1f",
      playBgHover: "#333336",
      playIcon: "#ffffff",
      icon: "#3a3a3c",
    };
  }
  if (theme === "midnight-ocean") {
    return {
      isLight: false,
      bg: "#0e1526",
      sidebar: "#121c30",
      bar: "#131d33",
      stage: "#090f1d",
      surface: "#1a2742",
      control: "#243557",
      controlHover: "#304670",
      hoverSubtle: "#ffffff0d",
      hairline: "#223352",
      text: "#f0f7ff",
      secondary: "#9bb3d4",
      muted: "#6982a6",
      accent: acc,
      accentHover: acc,
      sliderTrack: "#2a3d61",
      sliderVol: "#c7daf2",
      playBg: "#ffffff",
      playBgHover: "#e6e6eb",
      playIcon: "#121215",
      icon: "#d1dceb",
    };
  }
  if (theme === "emerald-noir") {
    return {
      isLight: false,
      bg: "#0c1614",
      sidebar: "#101d1a",
      bar: "#111f1c",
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
      accentHover: acc,
      sliderTrack: "#26423b",
      sliderVol: "#cbe3db",
      playBg: "#ffffff",
      playBgHover: "#e6e6eb",
      playIcon: "#121215",
      icon: "#cde3db",
    };
  }
  return {
    isLight: false,
    bg: "#161618",
    sidebar: "#1c1c1e",
    bar: "#19191c",
    stage: "#101014",
    surface: "#232326",
    control: "#2c2c30",
    controlHover: "#3a3a40",
    hoverSubtle: "#ffffff0d",
    hairline: "#2a2a2e",
    text: "#f5f5f7",
    secondary: "#98989f",
    muted: "#63636a",
    accent: acc,
    accentHover: "#ff4569",
    sliderTrack: "#38383f",
    sliderVol: "#d1d1d6",
    playBg: "#ffffff",
    playBgHover: "#e6e6eb",
    playIcon: "#121215",
    icon: "#d1d1d6",
  };
}

const ui = signal<MusicUi>(buildMusicUi("macos-dark"));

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
  "01-Sleepy-Cat.mp3": { title: "Sleepy Cat", artist: "Alejandro Magana" },
  "02-Sweet-September.mp3": { title: "Sweet September", artist: "Arulo" },
  "03-You-Got-Jazz.mp3": { title: "You Got Jazz", artist: "Diego Nava" },
  "04-Good-Morning.mp3": { title: "Good Morning", artist: "EwokOS Studio" },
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
const TOP_H = 48;
const BOTTOM_H = 96;
const STAGE_PAD = 16;

function App() {
  const tracks = signal<TrackInfo[]>([]);
  const currentIdx = signal(0);
  const status = signal<AudioStatus>({});
  const subId = signal<string | null>(null);
  const showSidebar = signal(true);
  const winSize = signal({ w: 900, h: 580 });
  const lastRectKey = signal("");

  const sendCmd = async (cmd: string) => {
    const id = subId();
    if (!id) return;
    try {
      await host.call("ewok.subsurface.cmd", { id, cmd });
    } catch {}
  };

  const computeStageRect = (w: number, h: number, sidebar: boolean) => {
    const left = sidebar ? SIDEBAR_W : 0;
    const x = Math.round(left + STAGE_PAD + 1);
    const y = Math.round(TOP_H + STAGE_PAD + 1);
    const rw = Math.max(120, Math.round(w - left - STAGE_PAD * 2 - 2));
    const rh = Math.max(80, Math.round(h - TOP_H - BOTTOM_H - STAGE_PAD * 2 - 2));
    return { x, y, w: rw, h: rh };
  };

  const syncSubsurfaceRect = () => {
    const id = subId();
    if (!id) return;
    const sz = winSize();
    const r = computeStageRect(sz.w, sz.h, showSidebar());
    const key = `${r.x},${r.y},${r.w},${r.h}`;
    if (key === lastRectKey()) return;
    lastRectKey.set(key);
    void sendCmd(`rect ${r.x} ${r.y} ${r.w} ${r.h} 1`);
  };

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
        const sz = winSize();
        const r = computeStageRect(sz.w, sz.h, showSidebar());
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

  const selectTrack = async (idx: number) => {
    const list = tracks();
    if (idx < 0 || idx >= list.length) return;
    currentIdx.set(idx);
    await sendCmd(`load ${list[idx].path}`);
  };

  const togglePlay = async () => {
    await sendCmd(status().playing === false ? "play" : "pause");
  };

  const stepTrack = async (delta: number) => {
    const list = tracks();
    if (list.length === 0) return;
    await selectTrack((currentIdx() + delta + list.length) % list.length);
  };

  const scrubVal = signal<number | null>(null);
  const savedVol = signal(85);

  const seekToRatio = async (ratio: number) => {
    const dur = status().durationMs ?? 0;
    if (dur <= 0) return;
    const ms = Math.max(0, Math.min(dur, Math.round(dur * ratio)));
    await sendCmd(`seek ${ms}`);
  };

  const setVolume = async (vol: number) => {
    const next = Math.max(0, Math.min(100, Math.round(vol)));
    if (next > 0) savedVol.set(next);
    await sendCmd(`vol ${next}`);
  };

  const toggleMute = async () => {
    const cur = status().volume ?? 85;
    if (cur > 0) {
      savedVol.set(cur);
      await sendCmd("vol 0");
    } else {
      await sendCmd(`vol ${Math.max(25, savedVol())}`);
    }
  };

  const toggleSidebar = () => {
    showSidebar.set(!showSidebar());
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
        ui.set(buildMusicUi(thJson?.theme ?? "macos-dark", shJson?.accent));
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
        ui.set(buildMusicUi(curTheme, curAccent));
      }
    });
    void (async () => {
      await loadTheme();
      const firstPath = await loadLibrary();
      await attachSubsurface(firstPath);
      syncSubsurfaceRect();
    })();
    setInterval(() => {
      const id = subId();
      if (!id) return;
      void (async () => {
        try {
          const st = (await host.call("ewok.subsurface.status", { id })) as AudioStatus;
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
      {/* Left Sidebar (Collapsible, Clean Apple Music Style) */}
      {() =>
        showSidebar() ? (
          <View
            style={{
              width: SIDEBAR_W,
              height: "100%",
              backgroundColor: ui().sidebar,
              borderRightWidth: 1,
              borderColor: ui().hairline,
              flexDirection: "column",
              paddingTop: 14,
              paddingBottom: 14,
              paddingHorizontal: 10,
            }}
          >
            <Text
              style={{
                fontSize: 11,
                fontWeight: "600",
                color: ui().muted,
                paddingHorizontal: 10,
                marginBottom: 8,
              }}
            >
              LIBRARY
            </Text>

            <Scroll style={{ flex: 1 }}>
              <View style={{ flexDirection: "column", gap: 2 }}>
                {() =>
                  tracks().map((t, idx) => {
                    const active = idx === currentIdx();
                    return (
                      <Button
                        key={t.path}
                        onPress={() => void selectTrack(idx)}
                        hoverStyle={{ backgroundColor: active ? ui().accentHover : "#ffffff0d" }}
                        style={{
                          paddingVertical: 8,
                          paddingHorizontal: 10,
                          borderRadius: 8,
                          backgroundColor: active ? ui().accent : "transparent",
                          alignItems: "flex-start",
                        }}
                      >
                        <View style={{ flexDirection: "column", gap: 1 }}>
                          <Text
                            style={{
                              fontSize: 13,
                              fontWeight: active ? "600" : "500",
                              color: active ? "#ffffff" : ui().text,
                            }}
                          >
                            {t.title}
                          </Text>
                          <Text
                            style={{
                              fontSize: 11,
                              color: active ? "#ffdbe3" : ui().secondary,
                            }}
                          >
                            {t.artist}
                          </Text>
                        </View>
                      </Button>
                    );
                  })
                }
              </View>
            </Scroll>
          </View>
        ) : null
      }

      {/* Right Responsive Main Stage */}
      <View style={{ flex: 1, height: "100%", flexDirection: "column" }}>
        {/* Minimal Header Bar (48px) */}
        <View
          style={{
            height: TOP_H,
            paddingHorizontal: 16,
            borderBottomWidth: 1,
            borderColor: ui().hairline,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
          }}
        >
          <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
            {() => (
              <Button
                onPress={toggleSidebar}
                hoverStyle={{ backgroundColor: ui().controlHover }}
                style={{
                  width: 30,
                  height: 28,
                  borderRadius: 7,
                  backgroundColor: showSidebar() ? ui().control : "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image src={ICONS.sidebar} style={{ width: 16, height: 16, tintColor: ui().icon }} />
              </Button>
            )}

            {() => {
              const cur = tracks()[currentIdx()];
              return (
                <View style={{ flexDirection: "row", alignItems: "center", gap: 8 }}>
                  <Text style={{ fontSize: 14, fontWeight: "600", color: ui().text }}>
                    {cur ? cur.title : "Music"}
                  </Text>
                  {cur ? (
                    <Text style={{ fontSize: 12, color: ui().secondary }}>
                      {cur.artist}
                    </Text>
                  ) : null}
                </View>
              );
            }}
          </View>

          {/* Clean Apple Segmented Mode Control */}
          {() => {
            const activeMode = status().mode ?? 0;
            return (
              <View
                style={{
                  flexDirection: "row",
                  alignItems: "center",
                  backgroundColor: ui().surface,
                  borderRadius: 8,
                  padding: 2,
                  gap: 2,
                }}
              >
                {MODES.map((m) => {
                  const sel = activeMode === m.id;
                  return (
                    <Button
                      key={m.id}
                      onPress={() => void sendCmd(`mode ${m.id}`)}
                      hoverStyle={{ backgroundColor: sel ? ui().controlHover : "#ffffff0a" }}
                      style={{
                        height: 24,
                        paddingHorizontal: 10,
                        borderRadius: 6,
                        backgroundColor: sel ? ui().control : "transparent",
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text
                        style={{
                          fontSize: 11,
                          fontWeight: sel ? "600" : "400",
                          color: sel ? ui().text : ui().secondary,
                        }}
                      >
                        {m.label}
                      </Text>
                    </Button>
                  );
                })}
              </View>
            );
          }}
        </View>

        {/* Responsive Subsurface Visualizer Frame */}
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

        {/* Minimal Apple Transport & Scrubber Bar (96px) */}
        <View
          style={{
            height: BOTTOM_H,
            paddingHorizontal: 20,
            paddingTop: 4,
            paddingBottom: 14,
            borderTopWidth: 1,
            borderColor: ui().hairline,
            backgroundColor: ui().bar,
            flexDirection: "column",
            justifyContent: "space-between",
          }}
        >
          {/* Sleek Timeline Slider (vertically centered) */}
          {() => {
            const st = status();
            const dur = st.durationMs ?? 0;
            const live = scrubVal();
            const val =
              live !== null
                ? live
                : dur > 0
                  ? Math.min(1000, Math.round(((st.positionMs ?? 0) * 1000) / dur))
                  : 0;
            const shownPos = live !== null && dur > 0 ? Math.round((dur * live) / 1000) : (st.positionMs ?? 0);
            return (
              <View style={{ height: 22, flexDirection: "row", alignItems: "center", gap: 10 }}>
                <Text style={{ width: 38, fontSize: 11, color: ui().secondary }}>
                  {formatTime(shownPos)}
                </Text>
                <View style={{ flex: 1, height: 20, justifyContent: "center" }}>
                  <Slider
                    value={val}
                    min={0}
                    max={1000}
                    step={2}
                    onChange={({ value }: { value: number }) => {
                      if (typeof value === "number") scrubVal.set(value);
                    }}
                    onChangeEnd={({ value }: { value: number }) => {
                      scrubVal.set(null);
                      if (typeof value === "number") void seekToRatio(value / 1000);
                    }}
                    trackStyle={{ height: 20, justifyContent: "center" }}
                    indicatorStyle={{ height: 4, borderRadius: 2, backgroundColor: "#38383f" }}
                    rangeStyle={{ height: 4, borderRadius: 2, backgroundColor: ui().accent }}
                    thumbStyle={{
                      width: 12,
                      height: 12,
                      borderRadius: 6,
                      backgroundColor: "#ffffff",
                      borderWidth: 1,
                      borderColor: "#00000044",
                    }}
                  />
                </View>
                <Text style={{ width: 38, fontSize: 11, color: ui().secondary, textAlign: "right" }}>
                  {formatTime(dur)}
                </Text>
              </View>
            );
          }}

          {/* Transport Controls + Volume */}
          {() => {
            const st = status();
            const playing = st.playing !== false;
            const vol = st.volume ?? 85;
            const muted = vol <= 0;
            return (
              <View
                style={{
                  height: 40,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                }}
              >
                {/* Subtle left info (balanced width with right volume cluster) */}
                <Text style={{ width: 146, fontSize: 11, color: ui().muted }}>
                  {`${st.fps ?? 0} fps · ${Math.round((st.sampleRate ?? 48000) / 1000)} kHz`}
                </Text>

                {/* Centered Play Controls */}
                <View style={{ flexDirection: "row", alignItems: "center", gap: 14 }}>
                  <Button
                    onPress={() => void stepTrack(-1)}
                    hoverStyle={{ backgroundColor: ui().hoverSubtle }}
                    style={{
                      width: 34,
                      height: 34,
                      borderRadius: 17,
                      backgroundColor: "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image src={ICONS.prev} style={{ width: 16, height: 16, tintColor: ui().text }} />
                  </Button>

                  <Button
                    onPress={() => void togglePlay()}
                    hoverStyle={{ backgroundColor: ui().playBgHover }}
                    style={{
                      width: 38,
                      height: 38,
                      borderRadius: 19,
                      backgroundColor: ui().playBg,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image
                      src={playing ? ICONS.pauseDark : ICONS.playDark}
                      style={{ width: 18, height: 18, tintColor: ui().playIcon }}
                    />
                  </Button>

                  <Button
                    onPress={() => void stepTrack(1)}
                    hoverStyle={{ backgroundColor: ui().hoverSubtle }}
                    style={{
                      width: 34,
                      height: 34,
                      borderRadius: 17,
                      backgroundColor: "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image src={ICONS.next} style={{ width: 16, height: 16, tintColor: ui().text }} />
                  </Button>
                </View>

                {/* Right Speaker Mute Toggle + Centered Volume Slider */}
                <View style={{ width: 146, flexDirection: "row", alignItems: "center", gap: 8 }}>
                  <Button
                    onPress={() => void toggleMute()}
                    hoverStyle={{ backgroundColor: "#ffffff14" }}
                    style={{
                      width: 26,
                      height: 26,
                      borderRadius: 6,
                      backgroundColor: "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image
                      src={muted ? ICONS.volMute : ICONS.volHigh}
                      style={{ width: 16, height: 16, tintColor: muted ? undefined : ui().icon }}
                    />
                  </Button>
                  <View style={{ flex: 1, height: 20, justifyContent: "center" }}>
                    <Slider
                      value={vol}
                      min={0}
                      max={100}
                      step={2}
                      onChange={({ value }: { value: number }) => {
                        if (typeof value === "number") void setVolume(value);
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
                        borderColor: "#00000044",
                      }}
                    />
                  </View>
                </View>
              </View>
            );
          }}
        </View>
      </View>
    </View>
  );
}

mount(() => (
  <Window id="main" defaultSize={{ width: 900, height: 580 }}>
    {App}
  </Window>
));
