// Video — Pure-NSH Responsive Video Player for EwokOS Desktop
// QuickTime / Apple TV–inspired minimal theater interface over Desk Protocol v1.1 Subsurface Swapchain.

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
  skipBack: svgUri(
    `<path d="M12 5.2C15.9 5.2 19 8.3 19 12.2C19 16.1 15.9 19.2 12 19.2C8.6 19.2 5.8 16.8 5.2 13.6" stroke="#d1d1d6" stroke-width="1.8" stroke-linecap="round"/>` +
      `<path d="M8.8 5.6L5.5 6.8L7.4 9.7" stroke="#d1d1d6" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<path d="M6.2 6.8C7.6 5.8 9.7 5.2 12 5.2" stroke="#d1d1d6" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  skipFwd: svgUri(
    `<path d="M12 5.2C8.1 5.2 5 8.3 5 12.2C5 16.1 8.1 19.2 12 19.2C15.4 19.2 18.2 16.8 18.8 13.6" stroke="#d1d1d6" stroke-width="1.8" stroke-linecap="round"/>` +
      `<path d="M15.2 5.6L18.5 6.8L16.6 9.7" stroke="#d1d1d6" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<path d="M17.8 6.8C16.4 5.8 14.3 5.2 12 5.2" stroke="#d1d1d6" stroke-width="1.8" stroke-linecap="round"/>`,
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

interface VideoUi {
  isLight: boolean;
  bg: string;
  sidebar: string;
  bar: string;
  theater: string;
  control: string;
  controlHover: string;
  hoverSubtle: string;
  hairline: string;
  text: string;
  secondary: string;
  muted: string;
  accent: string;
  sliderTrack: string;
  sliderVol: string;
  playBg: string;
  playBgHover: string;
  playIcon: string;
  icon: string;
}

function buildVideoUi(theme: string, accent?: string): VideoUi {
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
      sidebar: "#f0f2f6",
      bar: "#f5f6f9",
      theater: "#050507",
      control: "#ffffff",
      controlHover: "#e2e5ed",
      hoverSubtle: "#0000000c",
      hairline: "#d8dce3",
      text: "#1d1d1f",
      secondary: "#515154",
      muted: "#7c7c82",
      accent: acc,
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
      bg: "#0c1322",
      sidebar: "#111b2e",
      bar: "#131d33",
      theater: "#050812",
      control: "#223252",
      controlHover: "#2e436b",
      hoverSubtle: "#ffffff0d",
      hairline: "#20314f",
      text: "#f0f7ff",
      secondary: "#9bb3d4",
      muted: "#6982a6",
      accent: acc,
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
      bg: "#0a1412",
      sidebar: "#0f1c19",
      bar: "#111f1c",
      theater: "#040a08",
      control: "#1d342e",
      controlHover: "#28473f",
      hoverSubtle: "#ffffff0d",
      hairline: "#1d332d",
      text: "#ecfdf5",
      secondary: "#9abfb3",
      muted: "#678c80",
      accent: acc,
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
    bg: "#0e0e11",
    sidebar: "#18181b",
    bar: "#161619",
    theater: "#050507",
    control: "#2a2a30",
    controlHover: "#383840",
    hoverSubtle: "#ffffff0d",
    hairline: "#26262b",
    text: "#f5f5f7",
    secondary: "#98989f",
    muted: "#63636a",
    accent: acc,
    sliderTrack: "#38383f",
    sliderVol: "#d1d1d6",
    playBg: "#ffffff",
    playBgHover: "#e6e6eb",
    playIcon: "#121215",
    icon: "#d1d1d6",
  };
}

const ui = signal<VideoUi>(buildVideoUi("macos-dark"));

interface VideoClip {
  name: string;
  title: string;
  path: string;
  sizeMb: string;
}

interface VideoStatus {
  ok?: boolean;
  playing?: boolean;
  muted?: boolean;
  volume?: number;
  positionMs?: number;
  durationMs?: number;
  width?: number;
  height?: number;
  frameIdx?: number;
  frameCount?: number;
  fps?: number;
  sourceFps?: number;
  hasAudio?: boolean;
  path?: string;
}

const KNOWN_CLIPS: Record<string, string> = {
  "01-Remotion-120fps.avi": "Remotion 120fps",
  "02-BigBuckBunny-60fps.avi": "Big Buck Bunny",
};

function formatTime(ms: number): string {
  const s = Math.max(0, Math.floor(ms / 1000));
  const m = Math.floor(s / 60);
  const rem = s % 60;
  return `${m}:${rem < 10 ? "0" : ""}${rem}`;
}

function prettyClip(name: string, path: string, size: number): VideoClip {
  const known = KNOWN_CLIPS[name];
  const title =
    known ??
    name
      .replace(/\.avi$/i, "")
      .replace(/^\d+[-_ ]*/, "")
      .replace(/[-_]+/g, " ");
  return { name, title, path, sizeMb: `${(size / (1024 * 1024)).toFixed(1)} MB` };
}

const SIDEBAR_W = 210;
const TOP_H = 44;
const BOTTOM_H = 82;
const STAGE_PAD = 12;

function App() {
  const clips = signal<VideoClip[]>([]);
  const currentIdx = signal(0);
  const status = signal<VideoStatus>({});
  const subId = signal<string | null>(null);
  const showSidebar = signal(true);
  const winSize = signal({ w: 960, h: 600 });
  const lastRectKey = signal("");

  const sendCmd = async (cmd: string) => {
    const id = subId();
    if (!id) return;
    try {
      await host.call("ewok.subsurface.cmd", { id, cmd });
    } catch {}
  };

  // Aspect-ratio-preserving 16:9 theater rect centered inside the live viewport
  const computeVideoRect = (w: number, h: number, sidebar: boolean) => {
    const left = sidebar ? SIDEBAR_W : 0;
    const availW = Math.max(160, w - left - STAGE_PAD * 2);
    const availH = Math.max(90, h - TOP_H - BOTTOM_H - STAGE_PAD * 2);
    const srcW = status().width ?? 640;
    const srcH = status().height ?? 360;
    const aspect = srcW > 0 && srcH > 0 ? srcW / srcH : 16 / 9;

    let vw = availW;
    let vh = vw / aspect;
    if (vh > availH) {
      vh = availH;
      vw = vh * aspect;
    }
    const x = Math.round(left + STAGE_PAD + (availW - vw) / 2);
    const y = Math.round(TOP_H + STAGE_PAD + (availH - vh) / 2);
    return { x, y, w: Math.max(64, Math.round(vw)), h: Math.max(36, Math.round(vh)) };
  };

  const syncSubsurfaceRect = () => {
    const id = subId();
    if (!id) return;
    const sz = winSize();
    const r = computeVideoRect(sz.w, sz.h, showSidebar());
    const key = `${r.x},${r.y},${r.w},${r.h}`;
    if (key === lastRectKey()) return;
    lastRectKey.set(key);
    void sendCmd(`rect ${r.x} ${r.y} ${r.w} ${r.h} 1`);
  };

  const loadLibrary = async () => {
    try {
      const res = (await host.call("ewok.fs.list", { path: "/usr/media/video" })) as {
        entries?: Array<{ name: string; kind: string; size?: number }>;
      };
      const items = (res?.entries ?? [])
        .filter((e) => e.kind === "file" && e.name.toLowerCase().endsWith(".avi"))
        .sort((a, b) => a.name.localeCompare(b.name))
        .map((e) => prettyClip(e.name, `/usr/media/video/${e.name}`, e.size ?? 0));
      if (items.length > 0) {
        clips.set(items);
        return items[0].path;
      }
    } catch {}
    return "/usr/media/video/01-Remotion-120fps.avi";
  };

  const attachSubsurface = async (firstPath: string) => {
    for (let attempt = 0; attempt < 25; attempt++) {
      try {
        const sz = winSize();
        const r = computeVideoRect(sz.w, sz.h, showSidebar());
        const att = (await host.call("ewok.subsurface.attach", {
          kind: "video",
          x: r.x,
          y: r.y,
          width: r.w,
          height: r.h,
          media: firstPath,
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

  const selectClip = async (idx: number) => {
    const list = clips();
    if (idx < 0 || idx >= list.length) return;
    currentIdx.set(idx);
    await sendCmd(`load ${list[idx].path}`);
  };

  const togglePlay = async () => {
    await sendCmd(status().playing === false ? "play" : "pause");
  };

  const scrubVal = signal<number | null>(null);

  const toggleMute = async () => {
    await sendCmd(`mute ${status().muted ? 0 : 1}`);
  };

  const seekBy = async (deltaMs: number) => {
    const st = status();
    const dur = st.durationMs ?? 0;
    if (dur <= 0) return;
    const next = Math.max(0, Math.min(dur - 100, (st.positionMs ?? 0) + deltaMs));
    await sendCmd(`seek ${next}`);
  };

  const seekRatio = async (ratio: number) => {
    const dur = status().durationMs ?? 0;
    if (dur <= 0) return;
    await sendCmd(`seek ${Math.max(0, Math.min(dur - 50, Math.round(dur * ratio)))}`);
  };

  const setVolume = async (vol: number) => {
    const next = Math.max(0, Math.min(100, Math.round(vol)));
    await sendCmd(`vol ${next}`);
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
        ui.set(buildVideoUi(thJson?.theme ?? "macos-dark", shJson?.accent));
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
        ui.set(buildVideoUi(curTheme, curAccent));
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
          const st = (await host.call("ewok.subsurface.status", { id })) as VideoStatus;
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
      {/* Collapsible Playlist Sidebar */}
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
              VIDEOS
            </Text>

            <Scroll style={{ flex: 1 }}>
              <View style={{ flexDirection: "column", gap: 2 }}>
                {() =>
                  clips().map((clip, idx) => {
                    const active = idx === currentIdx();
                    return (
                      <Button
                        key={clip.path}
                        onPress={() => void selectClip(idx)}
                        hoverStyle={{ backgroundColor: active ? "#0a84ff33" : "#ffffff0d" }}
                        style={{
                          paddingVertical: 8,
                          paddingHorizontal: 10,
                          borderRadius: 8,
                          backgroundColor: active ? "#0a84ff26" : "transparent",
                          alignItems: "flex-start",
                        }}
                      >
                        <View style={{ flexDirection: "column", gap: 1 }}>
                          <Text
                            style={{
                              fontSize: 13,
                              fontWeight: active ? "600" : "500",
                              color: active ? "#5eb0ff" : ui().text,
                            }}
                          >
                            {clip.title}
                          </Text>
                          <Text style={{ fontSize: 11, color: ui().muted }}>
                            {clip.sizeMb}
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

      {/* Right Full-Bleed Theater Stage */}
      <View style={{ flex: 1, height: "100%", flexDirection: "column", backgroundColor: ui().theater }}>
        {/* Minimal Top Bar (44px) */}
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
            <Text style={{ fontSize: 14, fontWeight: "600", color: ui().text }}>
              {() => clips()[currentIdx()]?.title ?? "Video"}
            </Text>
          </View>

          {() => {
            const st = status();
            return (
              <Text style={{ fontSize: 11, color: ui().secondary }}>
                {`${st.width ?? 640}×${st.height ?? 360} · ${st.fps ?? 0}/${st.sourceFps ?? 60} fps`}
              </Text>
            );
          }}
        </View>

        {/* Responsive Pure Black Cinema Viewport */}
        <View style={{ flex: 1, backgroundColor: ui().theater }} />

        {/* Sleek QuickTime-style Bottom Bar (82px) */}
        <View
          style={{
            height: BOTTOM_H,
            paddingHorizontal: 18,
            paddingTop: 4,
            paddingBottom: 12,
            backgroundColor: ui().bar,
            borderTopWidth: 1,
            borderColor: ui().hairline,
            flexDirection: "column",
            justifyContent: "space-between",
          }}
        >
          {/* Native Drag/Click Scrubber (vertically centered) */}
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
                      if (typeof value === "number") void seekRatio(value / 1000);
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

          {/* Clean Playback Controls */}
          {() => {
            const st = status();
            const playing = st.playing !== false;
            const muted = st.muted === true;
            const vol = st.volume ?? 85;
            return (
              <View
                style={{
                  height: 38,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                }}
              >
                <Text style={{ width: 146, fontSize: 11, color: ui().muted }}>
                  {`Frame ${st.frameIdx ?? 0} / ${st.frameCount ?? 0}`}
                </Text>

                <View style={{ flexDirection: "row", alignItems: "center", gap: 12 }}>
                  <Button
                    onPress={() => void seekBy(-5000)}
                    hoverStyle={{ backgroundColor: "#ffffff14" }}
                    style={{
                      height: 30,
                      paddingHorizontal: 8,
                      borderRadius: 8,
                      backgroundColor: "transparent",
                      flexDirection: "row",
                      alignItems: "center",
                      justifyContent: "center",
                      gap: 4,
                    }}
                  >
                    <Image src={ICONS.skipBack} style={{ width: 15, height: 15, tintColor: ui().icon }} />
                    <Text style={{ fontSize: 11, color: ui().secondary }}>5s</Text>
                  </Button>

                  <Button
                    onPress={() => void togglePlay()}
                    hoverStyle={{ backgroundColor: ui().playBgHover }}
                    style={{
                      width: 36,
                      height: 36,
                      borderRadius: 18,
                      backgroundColor: ui().playBg,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image
                      src={playing ? ICONS.pauseDark : ICONS.playDark}
                      style={{ width: 17, height: 17, tintColor: ui().playIcon }}
                    />
                  </Button>

                  <Button
                    onPress={() => void seekBy(5000)}
                    hoverStyle={{ backgroundColor: ui().hoverSubtle }}
                    style={{
                      height: 30,
                      paddingHorizontal: 8,
                      borderRadius: 8,
                      backgroundColor: "transparent",
                      flexDirection: "row",
                      alignItems: "center",
                      justifyContent: "center",
                      gap: 4,
                    }}
                  >
                    <Text style={{ fontSize: 11, color: ui().secondary }}>5s</Text>
                    <Image src={ICONS.skipFwd} style={{ width: 15, height: 15, tintColor: ui().icon }} />
                  </Button>
                </View>

                <View style={{ width: 146, flexDirection: "row", alignItems: "center", gap: 8 }}>
                  <Button
                    onPress={() => void toggleMute()}
                    hoverStyle={{ backgroundColor: "#ffffff14" }}
                    style={{
                      width: 26,
                      height: 26,
                      borderRadius: 6,
                      backgroundColor: muted ? "#ff453a22" : "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image
                      src={muted || vol <= 0 ? ICONS.volMute : ICONS.volHigh}
                      style={{ width: 16, height: 16, tintColor: muted || vol <= 0 ? undefined : ui().icon }}
                    />
                  </Button>
                  <View style={{ flex: 1, height: 20, justifyContent: "center" }}>
                    <Slider
                      value={muted ? 0 : vol}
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
  <Window id="main" defaultSize={{ width: 960, height: 600 }}>
    {App}
  </Window>
));
