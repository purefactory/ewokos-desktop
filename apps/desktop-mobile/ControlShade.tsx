// Authentic iPadOS-style Control Center Shade (POPUP pulled down from top-right).
//
// Modular 4-column iPadOS layout:
//   Row 1: 2x2 Connectivity capsule (Airplane, AirDrop, Wi-Fi, Bluetooth) + Now Playing card
//   Row 2: Orientation Lock + Dark/Light + Focus pill | Dual Vertical Sliders (Brightness & Volume)
//   Row 3: 4 quick-action utility tiles (Rotate Display, Night Shift, Activity Monitor, Settings)

import { cleanup, effect, host, Image, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";
import {
  type AppEntry,
  mergeShellPrefs,
  shellApps,
  shellDisplay,
  shellDisplayApi,
  shellPrefs,
  shellTheme,
  shellTokens,
} from "./shared/shell";
import { STATUS_BAR_H } from "./StatusBar";

export interface ControlShadeProps {
  open: () => boolean;
  width: () => number;
  height?: () => number;
  keyboardOpen?: () => boolean;
  onToggleKeyboard?: () => void;
  onClose: () => void;
  onLaunchApp: (app: AppEntry) => void;
}

export function computeControlShadeBounds(displayWidth: number, displayHeight = 800) {
  const compact = displayWidth < 520;
  const width = compact
    ? Math.min(356, Math.max(296, displayWidth - 20))
    : Math.min(368, Math.max(336, displayWidth - 32));
  const x =
    displayWidth >= 680
      ? Math.max(16, displayWidth - width - 16)
      : Math.max(10, Math.floor((displayWidth - width) / 2));
  const idealH = 396;
  const maxH = Math.max(320, displayHeight - STATUS_BAR_H - 22);
  const height = Math.min(idealH, maxH);
  return { x, y: STATUS_BAR_H + 8, width, height };
}

function findRegistryApp(keys: string[]): AppEntry | undefined {
  const apps = shellApps();
  const lowered = keys.map((k) => k.toLowerCase());
  return apps.find(
    (a) =>
      lowered.includes(a.id.toLowerCase()) ||
      lowered.includes(a.shortId.toLowerCase()) ||
      lowered.includes(a.icon.toLowerCase()),
  );
}

const svgUri = (inner: string, color: string) =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="${color}" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">${inner}</svg>`,
  )}`;

const iconAirplane = (c: string) =>
  svgUri(`<path d="M17.8 19.2 16 11l3.5-3.5C21 6 21.5 4 21 3c-1-.5-3 0-4.5 1.5L13 8 4.8 6.2c-.5-.1-.9.1-1.1.5l-.3.5c-.2.5-.1 1 .3 1.3L9 12l-2 3H4l-1 1 3 2 2 3 1-1v-3l3-2 3.5 5.3c.3.4.8.5 1.3.3l.5-.2c.4-.3.6-.7.5-1.2z" fill="${c}" stroke="none"/>`, c);

const iconWifi = (c: string) =>
  svgUri(
    `<path d="M3 8.8a13.5 13.5 0 0 1 18 0"/><path d="M6.3 12.2a8.8 8.8 0 0 1 11.4 0"/><path d="M9.6 15.6a4.2 4.2 0 0 1 4.8 0"/><circle cx="12" cy="19" r="1.3" fill="${c}" stroke="none"/>`,
    c,
  );

const iconBluetooth = (c: string) =>
  svgUri(`<path d="m7 7 10 10-5 5V2l5 5L7 17"/>`, c);

const iconAirDrop = (c: string) =>
  svgUri(
    `<path d="M5.6 17.5a8.5 8.5 0 1 1 12.8 0"/><path d="M8.3 15.1a5 5 0 1 1 7.4 0"/><circle cx="12" cy="12" r="1.5" fill="${c}" stroke="none"/>`,
    c,
  );

const iconPrev = (c: string) =>
  svgUri(
    `<path d="M19 6v12l-8-6z" fill="${c}" stroke="none"/><path d="M11 6v12l-8-6z" fill="${c}" stroke="none"/>`,
    c,
  );

const iconNext = (c: string) =>
  svgUri(
    `<path d="M5 6v12l8-6z" fill="${c}" stroke="none"/><path d="M13 6v12l8-6z" fill="${c}" stroke="none"/>`,
    c,
  );

const iconPlay = (c: string) =>
  svgUri(`<path d="M7 5.5v13l11-6.5z" fill="${c}" stroke="none"/>`, c);

const iconPause = (c: string) =>
  svgUri(
    `<rect x="6" y="5" width="4" height="14" rx="1.2" fill="${c}" stroke="none"/><rect x="14" y="5" width="4" height="14" rx="1.2" fill="${c}" stroke="none"/>`,
    c,
  );

const iconMusic = (c: string) =>
  svgUri(
    `<path d="M9 17V6l11-2v11"/><circle cx="6.5" cy="17.5" r="2.5" fill="${c}" stroke="none"/><circle cx="17.5" cy="15.5" r="2.5" fill="${c}" stroke="none"/>`,
    c,
  );

// Authentic Apple iPadOS SF Symbol `airplayaudio`: concentric broadcast waves + solid center dot + upward triangle.
const iconAirPlayAudio = (c: string) =>
  svgUri(
    `<path d="M6.5 16.0a7.8 7.8 0 1 1 11.0 0"/><path d="M8.8 13.7a4.5 4.5 0 1 1 6.4 0"/><circle cx="12" cy="10.5" r="1.45" fill="${c}" stroke="none"/><path d="M12 14.5 16.1 19.8H7.9Z" fill="${c}" stroke="none"/>`,
    c,
  );

const iconRotateLock = (c: string) =>
  svgUri(
    `<path d="M21 12a9 9 0 1 1-2.6-6.4"/><path d="M21 4v5h-5"/><rect x="9" y="11" width="6" height="5" rx="1.2"/><path d="M10.5 11V9.5a1.5 1.5 0 0 1 3 0V11"/>`,
    c,
  );

const iconAppearance = (c: string) =>
  svgUri(
    `<circle cx="12" cy="12" r="8"/><path d="M12 4a8 8 0 0 1 0 16z" fill="${c}" stroke="none"/>`,
    c,
  );

const iconMoon = (c: string) =>
  svgUri(`<path d="M19.5 14.2A7.8 7.8 0 0 1 9.8 4.5a8.2 8.2 0 1 0 9.7 9.7z" fill="${c}" stroke="none"/>`, c);

const iconSun = (c: string) =>
  svgUri(
    `<circle cx="12" cy="12" r="4" fill="${c}" stroke="none"/><path d="M12 2.5v2.2M12 19.3v2.2M4.9 4.9l1.6 1.6M17.5 17.5l1.6 1.6M2.5 12h2.2M19.3 12h2.2M4.9 19.1l1.6-1.6M17.5 6.5l1.6-1.6"/>`,
    c,
  );

const iconVolume = (c: string, muted: boolean) =>
  muted
    ? svgUri(
        `<path d="M11 5 6 9H3v6h3l5 4z" fill="${c}" stroke="none"/><path d="m16 9 5 6M21 9l-5 6"/>`,
        c,
      )
    : svgUri(
        `<path d="M11 5 6 9H3v6h3l5 4z" fill="${c}" stroke="none"/><path d="M15.5 8.5a5 5 0 0 1 0 7"/><path d="M18.6 6a8.8 8.8 0 0 1 0 12"/>`,
        c,
      );

const iconRotateDisplay = (c: string) =>
  svgUri(
    `<rect x="4" y="6" width="11" height="14" rx="2"/><path d="M18.5 7A6.5 6.5 0 0 1 20 12"/><path d="M20 4.5V8h-3.5"/>`,
    c,
  );

const iconNightShift = (c: string) =>
  svgUri(
    `<circle cx="12" cy="12" r="4.5"/><path d="M12 3v2M12 19v2M5.6 5.6l1.4 1.4M17 17l1.4 1.4M3 12h2M19 12h2"/>`,
    c,
  );

const iconActivity = (c: string) =>
  svgUri(`<path d="M3 12h4l2.5-6 4.5 12 2.5-6H21"/>`, c);

const iconKeyboard = (c: string) =>
  svgUri(
    `<rect x="2.5" y="5.5" width="19" height="13" rx="2.4"/><path d="M6 9.5h1.5M10 9.5h1.5M14 9.5h1.5M17.5 9.5h.5M6 12.8h1.5M10 12.8h1.5M14 12.8h1.5M17.5 12.8h.5M7.5 16h9"/>`,
    c,
  );

const iconSettings = (c: string) =>
  svgUri(
    `<circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.6 1.6 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.6 1.6 0 0 0-1.8-.3 1.6 1.6 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.6 1.6 0 0 0-1-1.5 1.6 1.6 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.6 1.6 0 0 0 .3-1.8 1.6 1.6 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.6 1.6 0 0 0 1.5-1 1.6 1.6 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.6 1.6 0 0 0 1.8.3h.1a1.6 1.6 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.6 1.6 0 0 0 1 1.5 1.6 1.6 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.6 1.6 0 0 0-.3 1.8v.1a1.6 1.6 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.6 1.6 0 0 0-1.5 1z"/>`,
    c,
  );

type SliderEvent = {
  position?: { x: number; y: number };
  touches?: Array<{ position?: { x: number; y: number } }>;
};

function readLocalY(ev?: SliderEvent): number | null {
  if (!ev) return null;
  if (ev.position && typeof ev.position.y === "number") return ev.position.y;
  const t0 = ev.touches?.[0];
  if (t0?.position && typeof t0.position.y === "number") return t0.position.y;
  return null;
}

function readLocalX(ev?: SliderEvent): number | null {
  if (!ev) return null;
  if (ev.position && typeof ev.position.x === "number") return ev.position.x;
  const t0 = ev.touches?.[0];
  if (t0?.position && typeof t0.position.x === "number") return t0.position.x;
  return null;
}

interface AudioTrack {
  name: string;
  title: string;
  artist: string;
  path: string;
}

const KNOWN_AUDIO_META: Record<string, { title: string; artist: string }> = {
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

function prettyAudioTrack(name: string, path: string): AudioTrack {
  const known = KNOWN_AUDIO_META[name];
  if (known) return { name, title: known.title, artist: known.artist, path };
  const clean = name.replace(/\.mp3$/i, "").replace(/^\d+[-_ ]*/, "").replace(/[-_]+/g, " ");
  return { name, title: clean || name, artist: "Local Audio", path };
}

const DEFAULT_TRACKS: AudioTrack[] = Object.keys(KNOWN_AUDIO_META).map((name) =>
  prettyAudioTrack(name, `/usr/media/audio/${name}`),
);

export function ControlShade(props: ControlShadeProps) {
  const isLight = () => shellTokens()["--is-light"];
  const isPixel = () => shellTokens()["--is-pixel"];
  const isFluent = () => shellTokens()["--ui-style"] === "fluent";
  const accent = () => shellTokens()["--color-accent"];

  const airplaneMode = signal(false);
  const airDropOn = signal(true);
  const wifiOn = signal(true);
  const bluetoothOn = signal(true);
  const rotationLocked = signal(false);
  const focusOn = signal(false);
  const nightShiftOn = signal(false);
  const airPlayOn = signal(false);
  const tracks = signal<AudioTrack[]>(DEFAULT_TRACKS);
  const hasStarted = signal(false);
  const playing = signal(false);
  const trackIdx = signal(0);
  const audioSubId = signal<string | null>(null);
  const brightness = signal(0.76);
  const volume = signal(0.75);

  let activeSlider: "brightness" | "volume" | null = null;
  const SLIDER_H = 136;
  let attachingAudio: Promise<string | null> | null = null;
  let attachedPath = "";
  let lastVolSentAt = 0;
  let pendingVolTimer: ReturnType<typeof setTimeout> | null = null;

  // Lazily discover MP3 tracks under /usr/media/audio on first open.
  let audioScanned = false;
  effect(() => {
    if (!props.open() || audioScanned) return;
    audioScanned = true;
    void (async () => {
      try {
        const res = (await host.call("ewok.fs.list", { path: "/usr/media/audio" })) as {
          entries?: Array<{ name: string; kind: string }>;
        };
        const items = (res?.entries ?? [])
          .filter((e) => e.kind === "file" && e.name.toLowerCase().endsWith(".mp3"))
          .sort((a, b) => a.name.localeCompare(b.name))
          .map((e) => prettyAudioTrack(e.name, `/usr/media/audio/${e.name}`));
        if (items.length > 0) {
          tracks.set(items);
          if (trackIdx() >= items.length) trackIdx.set(0);
        }
      } catch {}
    })();
  });

  const sendAudioCmd = (cmd: string, idOverride?: string | null) => {
    const id = idOverride ?? audioSubId();
    if (!id) return;
    void host.call("ewok.subsurface.cmd", { id, cmd }).catch(() => {});
  };

  const sendVolumeThrottled = (ratio: number, immediate = false) => {
    const pct = Math.max(0, Math.min(100, Math.round(ratio * 100)));
    const id = audioSubId();
    if (!id) return;
    const now = Date.now();
    if (immediate || now - lastVolSentAt >= 40) {
      if (pendingVolTimer) {
        clearTimeout(pendingVolTimer);
        pendingVolTimer = null;
      }
      lastVolSentAt = now;
      sendAudioCmd(`volume ${pct}`, id);
    } else if (!pendingVolTimer) {
      pendingVolTimer = setTimeout(() => {
        pendingVolTimer = null;
        lastVolSentAt = Date.now();
        const latestPct = Math.max(0, Math.min(100, Math.round(volume() * 100)));
        sendAudioCmd(`volume ${latestPct}`);
      }, 40);
    }
  };

  const stopAudioEngine = () => {
    const id = audioSubId();
    if (!id) return;
    audioSubId.set(null);
    attachedPath = "";
    playing.set(false);
    void host.call("ewok.subsurface.cmd", { id, cmd: "quit" }).catch(() => {});
    void host.call("ewok.subsurface.detach", { id }).catch(() => {});
  };

  cleanup(() => {
    if (pendingVolTimer) {
      clearTimeout(pendingVolTimer);
      pendingVolTimer = null;
    }
    stopAudioEngine();
  });

  const ensureAudioEngine = async (initialPath: string): Promise<string | null> => {
    const existing = audioSubId();
    if (existing) return existing;
    if (attachingAudio) return attachingAudio;
    attachingAudio = (async () => {
      try {
        // Attach headless /bin/desk-audio offscreen (-200,-200) and immediately hide
        // its visualizer (`visible 0`) so PCM audio plays cleanly via /dev/audio even
        // after Control Center closes, with zero visual overlay.
        const att = (await host.call("ewok.subsurface.attach", {
          kind: "audio",
          x: -200,
          y: -200,
          width: 32,
          height: 32,
          media: initialPath,
        })) as { ok?: boolean; id?: string };
        if (att?.ok && att.id) {
          audioSubId.set(att.id);
          attachedPath = initialPath;
          const pct = Math.max(0, Math.min(100, Math.round(volume() * 100)));
          sendAudioCmd("visible 0", att.id);
          sendAudioCmd(`volume ${pct}`, att.id);
          // Reconcile if user skipped or paused while attach was in flight.
          const desired = currentTrack();
          if (desired.path !== attachedPath) {
            attachedPath = desired.path;
            sendAudioCmd(`load ${desired.path}`, att.id);
          }
          if (!playing()) {
            sendAudioCmd("pause", att.id);
          }
          return att.id;
        }
      } catch {}
      return null;
    })().finally(() => {
      attachingAudio = null;
    });
    return attachingAudio;
  };

  const togglePlay = () => {
    const next = !playing();
    hasStarted.set(true);
    playing.set(next);
    const id = audioSubId();
    if (!id) {
      if (next) {
        void ensureAudioEngine(currentTrack().path);
      }
      return;
    }
    sendAudioCmd(next ? "play" : "pause", id);
  };

  const stepTrack = (delta: number) => {
    const list = tracks();
    if (list.length === 0) return;
    const nextIdx = (trackIdx() + delta + list.length) % list.length;
    trackIdx.set(nextIdx);
    hasStarted.set(true);
    playing.set(true);
    const target = list[nextIdx];
    const id = audioSubId();
    if (!id) {
      void ensureAudioEngine(target.path);
      return;
    }
    attachedPath = target.path;
    sendAudioCmd(`load ${target.path}`, id);
  };

  // Keep Wi-Fi / Bluetooth toggles aligned with System Settings when changed externally.
  const effectiveWifi = () => {
    const pref = (shellPrefs() as { wifiEnabled?: boolean }).wifiEnabled;
    return typeof pref === "boolean" ? pref && !airplaneMode() : wifiOn() && !airplaneMode();
  };
  const effectiveBt = () => {
    const pref = (shellPrefs() as { bluetoothEnabled?: boolean }).bluetoothEnabled;
    return typeof pref === "boolean" ? pref && !airplaneMode() : bluetoothOn() && !airplaneMode();
  };

  const bounds = () => computeControlShadeBounds(props.width(), props.height ? props.height() : 800);

  const panelBg = () =>
    isPixel()
      ? "rgba(2, 16, 6, 0.94)"
      : isLight()
        ? "rgba(235, 240, 248, 0.88)"
        : "rgba(24, 28, 38, 0.84)";
  const panelBorder = () =>
    isPixel()
      ? "rgba(0, 255, 65, 0.42)"
      : isLight()
        ? "rgba(15, 23, 42, 0.12)"
        : "rgba(255, 255, 255, 0.16)";
  const moduleBg = () =>
    isPixel()
      ? "rgba(6, 36, 14, 0.88)"
      : isLight()
        ? "rgba(255, 255, 255, 0.72)"
        : "rgba(255, 255, 255, 0.12)";
  const circleOffBg = () =>
    isPixel()
      ? "rgba(0, 255, 65, 0.14)"
      : isLight()
        ? "rgba(15, 23, 42, 0.10)"
        : "rgba(255, 255, 255, 0.16)";
  const activeTileBg = () =>
    isPixel() ? "#00FF41" : isLight() ? "rgba(255, 255, 255, 0.96)" : "rgba(255, 255, 255, 0.92)";
  const fg = () => (isPixel() ? "#00FF41" : isLight() ? "#0f172a" : "#ffffff");
  const muted = () =>
    isPixel() ? "rgba(0, 255, 65, 0.65)" : isLight() ? "rgba(15, 23, 42, 0.56)" : "rgba(255, 255, 255, 0.60)";
  const sliderTrackBg = () =>
    isPixel()
      ? "rgba(4, 28, 10, 0.92)"
      : isLight()
        ? "rgba(15, 23, 42, 0.14)"
        : "rgba(255, 255, 255, 0.18)";
  const sliderFillBg = () => (isPixel() ? "#00FF41" : "#ffffff");

  const toggleAirplane = () => {
    const next = !airplaneMode();
    airplaneMode.set(next);
    if (next) {
      wifiOn.set(false);
      bluetoothOn.set(false);
      mergeShellPrefs({ wifiEnabled: false, bluetoothEnabled: false } as Partial<typeof shellPrefs extends () => infer T ? T : never>);
      void shellTheme.broadcast({ wifiEnabled: false, bluetoothEnabled: false } as never);
    } else {
      wifiOn.set(true);
      bluetoothOn.set(true);
      mergeShellPrefs({ wifiEnabled: true, bluetoothEnabled: true } as never);
      void shellTheme.broadcast({ wifiEnabled: true, bluetoothEnabled: true } as never);
    }
  };

  const toggleWifi = () => {
    const next = !effectiveWifi();
    if (next && airplaneMode()) airplaneMode.set(false);
    wifiOn.set(next);
    mergeShellPrefs({ wifiEnabled: next } as never);
    void shellTheme.broadcast({ wifiEnabled: next } as never);
  };

  const toggleBluetooth = () => {
    const next = !effectiveBt();
    if (next && airplaneMode()) airplaneMode.set(false);
    bluetoothOn.set(next);
    mergeShellPrefs({ bluetoothEnabled: next } as never);
    void shellTheme.broadcast({ bluetoothEnabled: next } as never);
    void host.call("ewok.bt.cmd", { op: next ? "open" : "close" }).catch(() => null);
  };

  const toggleTheme = () => {
    const nextTheme = isLight() ? "macos-dark" : "apple-light";
    const nextScheme: "dark" | "light" = isLight() ? "dark" : "light";
    mergeShellPrefs({ theme: nextTheme });
    void shellTheme.broadcast({ theme: nextTheme, colorScheme: nextScheme });
  };

  const rotateDisplay = () => {
    if (rotationLocked()) return;
    const cur = shellDisplay()?.rotation ?? 0;
    const next = ((cur + 90) % 360) as 0 | 90 | 180 | 270;
    void shellDisplayApi.setConfig({ rotation: next });
  };

  const updateSliderFromEvent = (
    which: "brightness" | "volume",
    ev?: SliderEvent,
    immediate = false,
  ) => {
    const ly = readLocalY(ev);
    if (ly === null) return;
    const ratio = Math.max(0, Math.min(1, 1 - ly / SLIDER_H));
    if (which === "brightness") {
      brightness.set(ratio);
    } else {
      volume.set(ratio);
      sendVolumeThrottled(ratio, immediate);
    }
  };

  const updateFluentSlider = (
    which: "brightness" | "volume",
    ev?: SliderEvent,
    immediate = false,
  ) => {
    const lx = readLocalX(ev);
    if (lx === null) return;
    const trackW = Math.max(120, bounds().width - 62);
    const ratio = Math.max(0, Math.min(1, lx / trackW));
    if (which === "brightness") {
      brightness.set(ratio);
    } else {
      volume.set(ratio);
      sendVolumeThrottled(ratio, immediate);
    }
  };

  const fluentTile = (
    label: string,
    active: () => boolean,
    glyph: (color: string) => string,
    onPress: () => void,
  ) => (
    <View
      accessible={true}
      role="button"
      accessibilityLabel={label}
      style={{
        flex: 1,
        flexDirection: "column",
        alignItems: "center",
        gap: 6,
      }}
      onPress={onPress}
    >
      <View
        hoverStyle={{ backgroundColor: active() ? accent() : "#FFFFFF1C" }}
        style={{
          width: "100%",
          height: 46,
          borderRadius: 4,
          borderWidth: 1,
          borderColor: active() ? accent() : "#FFFFFF18",
          backgroundColor: active() ? accent() : "#FFFFFF10",
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <Image
          src={glyph(active() ? "#000000" : fg())}
          style={{ width: 18, height: 18 }}
        />
      </View>
      <Text numberOfLines={1} style={{ fontSize: 11, color: fg(), textAlign: "center" }}>
        {label}
      </Text>
    </View>
  );

  const settingsApp = () => findRegistryApp(["com.ewokos.settings", "settings"]);
  const activityApp = () => findRegistryApp(["com.ewokos.taskmgr", "taskmgr", "activity"]);
  const musicApp = () => findRegistryApp(["com.ewokos.music", "music"]);
  const currentTrack = (): AudioTrack => {
    const list = tracks();
    if (list.length === 0) return DEFAULT_TRACKS[0];
    return list[trackIdx() % list.length];
  };

  const connectivityCircle = (
    label: string,
    active: () => boolean,
    activeColor: string,
    glyph: (color: string) => string,
    onPress: () => void,
  ) => (
    <View
      accessible={true}
      role="button"
      accessibilityLabel={label}
      style={{
        width: 52,
        height: 52,
        borderRadius: 26,
        backgroundColor: active() ? (isPixel() ? "#00FF41" : activeColor) : circleOffBg(),
        alignItems: "center",
        justifyContent: "center",
      }}
      onPress={onPress}
    >
      <Image
        src={glyph(active() ? (isPixel() ? "#021006" : "#ffffff") : fg())}
        style={{ width: 22, height: 22 }}
      />
    </View>
  );

  return (
    <Window
      id="mobile-shade"
      open={props.open()}
      kind="popup"
      frame="none"
      defaultPosition={{ x: bounds().x, y: bounds().y }}
      defaultSize={{ width: bounds().width, height: bounds().height }}
      transparent
      focusable={true}
      movable={false}
      resizable={false}
      taskbar={false}
      closable={false}
      onOpenChange={({ open }: { open: boolean }) => {
        if (!open) props.onClose();
      }}
    >
      <If when={props.open() && isFluent()}>
        {/* Authentic Windows 11 Tablet / Phone Fluent Quick Settings Shade */}
        <View
          accessible={true}
          accessibilityLabel="Quick Settings"
          style={{
            width: bounds().width,
            height: bounds().height,
            borderRadius: 8,
            backgroundColor: isLight() ? "rgba(243,243,243,0.96)" : "rgba(32,32,32,0.96)",
            borderWidth: 1,
            borderColor: isLight() ? "rgba(0,0,0,0.10)" : "rgba(255,255,255,0.12)",
            overflow: "hidden",
            flexDirection: "column",
            justifyContent: "space-between",
          }}
          onMouseUp={() => {
            activeSlider = null;
          }}
        >
          <View style={{ flex: 1, padding: 14, gap: 11, flexDirection: "column" }}>
            {/* Row 1: 3 Fluent Quick Toggle Tiles */}
            <View style={{ flexDirection: "row", gap: 8 }}>
              {fluentTile("Wi-Fi", effectiveWifi, iconWifi, toggleWifi)}
              {fluentTile("Bluetooth", effectiveBt, iconBluetooth, toggleBluetooth)}
              {fluentTile("Airplane", airplaneMode, iconAirplane, toggleAirplane)}
            </View>

            {/* Row 2: 3 Fluent Quick Toggle Tiles */}
            <View style={{ flexDirection: "row", gap: 8 }}>
              {fluentTile("Nearby sharing", airDropOn, iconAirDrop, () =>
                airDropOn.set(!airDropOn()),
              )}
              {fluentTile("Touch keyboard", () => Boolean(props.keyboardOpen?.()), iconKeyboard, () => {
                const willOpen = !(props.keyboardOpen?.() ?? false);
                props.onToggleKeyboard?.();
                if (willOpen) props.onClose();
              })}
              {fluentTile(isLight() ? "Light mode" : "Dark mode", () => !isLight(), iconNightShift, toggleTheme)}
            </View>

            {/* Compact Fluent Media Bar */}
            <View
              style={{
                flexDirection: "row",
                alignItems: "center",
                gap: 10,
                paddingHorizontal: 10,
                paddingVertical: 7,
                borderRadius: 4,
                backgroundColor: isLight() ? "rgba(0,0,0,0.05)" : "rgba(255,255,255,0.06)",
                borderWidth: 1,
                borderColor: isLight() ? "rgba(0,0,0,0.08)" : "rgba(255,255,255,0.08)",
              }}
            >
              <Button
                accessible={true}
                accessibilityLabel="Open Music"
                onPress={() => {
                  const target = musicApp();
                  if (target) {
                    stopAudioEngine();
                    props.onLaunchApp(target);
                  }
                }}
                style={{
                  width: 32,
                  height: 32,
                  borderRadius: 4,
                  backgroundColor: accent(),
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image src={iconMusic("#000000")} style={{ width: 16, height: 16 }} />
              </Button>
              <View style={{ flex: 1, gap: 1 }}>
                <Text numberOfLines={1} style={{ fontSize: 12, fontWeight: "600", color: fg() }}>
                  {() => (hasStarted() ? currentTrack().title : "Media Player")}
                </Text>
                <Text numberOfLines={1} style={{ fontSize: 10, color: muted() }}>
                  {() => (hasStarted() ? currentTrack().artist : "Tap play for local audio")}
                </Text>
              </View>
              <Button
                accessible={true}
                accessibilityLabel="Previous Track"
                style={{ width: 28, height: 28, borderRadius: 4, backgroundColor: "transparent", alignItems: "center", justifyContent: "center" }}
                onPress={() => stepTrack(-1)}
              >
                <Image src={iconPrev(fg())} style={{ width: 15, height: 15 }} />
              </Button>
              <Button
                accessible={true}
                accessibilityLabel="Play or Pause"
                style={{ width: 28, height: 28, borderRadius: 4, backgroundColor: "rgba(255,255,255,0.10)", alignItems: "center", justifyContent: "center" }}
                onPress={togglePlay}
              >
                <Image src={playing() ? iconPause(fg()) : iconPlay(fg())} style={{ width: 15, height: 15 }} />
              </Button>
              <Button
                accessible={true}
                accessibilityLabel="Next Track"
                style={{ width: 28, height: 28, borderRadius: 4, backgroundColor: "transparent", alignItems: "center", justifyContent: "center" }}
                onPress={() => stepTrack(1)}
              >
                <Image src={iconNext(fg())} style={{ width: 15, height: 15 }} />
              </Button>
            </View>

            {/* Horizontal Fluent Brightness Slider */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
              <Image src={iconSun(fg())} style={{ width: 16, height: 16 }} />
              <View
                accessible={true}
                role="slider"
                accessibilityLabel="Display Brightness"
                style={{ flex: 1, height: 22, justifyContent: "center" }}
                onPressDown={(ev?: SliderEvent) => {
                  activeSlider = "brightness";
                  updateFluentSlider("brightness", ev, true);
                }}
                onMouseMove={(ev?: SliderEvent) => {
                  if (activeSlider === "brightness") updateFluentSlider("brightness", ev);
                }}
                onPressUp={() => {
                  activeSlider = null;
                }}
              >
                <View style={{ height: 4, borderRadius: 2, backgroundColor: "#FFFFFF24", overflow: "hidden" }}>
                  <View
                    style={{
                      width: `${Math.round(brightness() * 100)}%`,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: accent(),
                    }}
                  />
                </View>
              </View>
            </View>

            {/* Horizontal Fluent Volume Slider */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
              <Image src={iconVolume(fg(), volume() <= 0.01)} style={{ width: 16, height: 16 }} />
              <View
                accessible={true}
                role="slider"
                accessibilityLabel="System Volume"
                style={{ flex: 1, height: 22, justifyContent: "center" }}
                onPressDown={(ev?: SliderEvent) => {
                  activeSlider = "volume";
                  updateFluentSlider("volume", ev, true);
                }}
                onMouseMove={(ev?: SliderEvent) => {
                  if (activeSlider === "volume") updateFluentSlider("volume", ev);
                }}
                onPressUp={() => {
                  activeSlider = null;
                }}
              >
                <View style={{ height: 4, borderRadius: 2, backgroundColor: "#FFFFFF24", overflow: "hidden" }}>
                  <View
                    style={{
                      width: `${Math.round(volume() * 100)}%`,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: accent(),
                    }}
                  />
                </View>
              </View>
            </View>
          </View>

          {/* Windows 11 Quick Settings Footer Bar */}
          <View
            style={{
              height: 44,
              backgroundColor: isLight() ? "#E8E8E8F8" : "#191919F8",
              borderTopWidth: 1,
              borderColor: isLight() ? "rgba(0,0,0,0.08)" : "rgba(255,255,255,0.08)",
              paddingHorizontal: 14,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            <Text style={{ fontSize: 12, color: fg() }}>100%  ·  Battery</Text>
            <View style={{ flexDirection: "row", alignItems: "center", gap: 6 }}>
              <View
                accessible={true}
                role="button"
                accessibilityLabel="Rotate display"
                hoverStyle={{ backgroundColor: "#FFFFFF14" }}
                style={{ width: 32, height: 32, borderRadius: 4, alignItems: "center", justifyContent: "center", opacity: rotationLocked() ? 0.45 : 1 }}
                onPress={rotateDisplay}
              >
                <Image src={iconRotateDisplay(fg())} style={{ width: 16, height: 16 }} />
              </View>
              <View
                accessible={true}
                role="button"
                accessibilityLabel="Task Manager"
                hoverStyle={{ backgroundColor: "#FFFFFF14" }}
                style={{ width: 32, height: 32, borderRadius: 4, alignItems: "center", justifyContent: "center" }}
                onPress={() => {
                  const target = activityApp();
                  if (target) props.onLaunchApp(target);
                  else props.onClose();
                }}
              >
                <Image src={iconActivity(fg())} style={{ width: 16, height: 16 }} />
              </View>
              <View
                accessible={true}
                role="button"
                accessibilityLabel="All settings"
                hoverStyle={{ backgroundColor: "#FFFFFF14" }}
                style={{ width: 32, height: 32, borderRadius: 4, alignItems: "center", justifyContent: "center" }}
                onPress={() => {
                  const target = settingsApp();
                  if (target) props.onLaunchApp(target);
                  else props.onClose();
                }}
              >
                <Image src={iconSettings(fg())} style={{ width: 16, height: 16 }} />
              </View>
            </View>
          </View>
        </View>
      </If>
      <If when={props.open() && !isFluent()}>
      <View
        accessible={true}
        accessibilityLabel="Control Center"
        style={{
          width: bounds().width,
          height: bounds().height,
          borderRadius: 30,
          backgroundColor: panelBg(),
          borderWidth: 1,
          borderColor: panelBorder(),
          boxShadow: "0 20 48 rgba(0, 0, 0, 0.44)",
          padding: 16,
          flexDirection: "column",
          gap: 12,
        }}
        onMouseUp={() => {
          activeSlider = null;
        }}
      >
        {/* Row 1: 2x2 Connectivity Module + Now Playing Card */}
        <View style={{ flexDirection: "row", gap: 12, height: 140 }}>
          {/* 2x2 Connectivity Glass Square */}
          <View
            style={{
              flex: 1,
              height: 140,
              borderRadius: 22,
              backgroundColor: moduleBg(),
              padding: 13,
              justifyContent: "space-between",
            }}
          >
            <View style={{ flexDirection: "row", justifyContent: "space-between", alignItems: "center" }}>
              {connectivityCircle("Airplane Mode", airplaneMode, "#FF9F0A", iconAirplane, toggleAirplane)}
              {connectivityCircle("AirDrop", airDropOn, "#30D158", iconAirDrop, () => airDropOn.set(!airDropOn()))}
            </View>
            <View style={{ flexDirection: "row", justifyContent: "space-between", alignItems: "center" }}>
              {connectivityCircle("Wi-Fi", effectiveWifi, "#0A84FF", iconWifi, toggleWifi)}
              {connectivityCircle("Bluetooth", effectiveBt, "#0A84FF", iconBluetooth, toggleBluetooth)}
            </View>
          </View>

          {/* Now Playing Media Card */}
          <View
            style={{
              flex: 1,
              height: 140,
              borderRadius: 22,
              backgroundColor: moduleBg(),
              padding: 13,
              justifyContent: "space-between",
            }}
          >
            <View style={{ flexDirection: "row", justifyContent: "space-between", alignItems: "flex-start" }}>
              <Button
                accessible={true}
                accessibilityLabel="Open Music App"
                onPress={() => {
                  const target = musicApp();
                  if (target) {
                    stopAudioEngine();
                    props.onLaunchApp(target);
                  }
                }}
                hoverStyle={{ opacity: 0.9 }}
                activeStyle={{ opacity: 0.78 }}
                style={{
                  width: 38,
                  height: 38,
                  borderRadius: 10,
                  backgroundColor: isPixel() ? "#00FF41" : "#FF375F",
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image
                  src={iconMusic(isPixel() ? "#021006" : "#ffffff")}
                  style={{ width: 20, height: 20 }}
                />
              </Button>
              <Button
                accessible={true}
                accessibilityLabel="AirPlay Audio"
                onPress={() => airPlayOn.set(!airPlayOn())}
                hoverStyle={{ opacity: 0.9 }}
                activeStyle={{ opacity: 0.75 }}
                style={{
                  width: 28,
                  height: 28,
                  borderRadius: 14,
                  backgroundColor: playing() || airPlayOn() ? accent() : circleOffBg(),
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image
                  src={iconAirPlayAudio(
                    playing() || airPlayOn() ? (isPixel() ? "#021006" : "#ffffff") : fg(),
                  )}
                  style={{ width: 16, height: 16 }}
                />
              </Button>
            </View>

            <View style={{ gap: 1 }}>
              <Text
                numberOfLines={1}
                style={{ fontSize: 13, fontWeight: "700", color: fg() }}
              >
                {() => (hasStarted() ? currentTrack().title : "Not Playing")}
              </Text>
              <Text
                numberOfLines={1}
                style={{ fontSize: 11, fontWeight: "500", color: muted() }}
              >
                {() => (hasStarted() ? currentTrack().artist : "Music")}
              </Text>
            </View>

            <View style={{ flexDirection: "row", justifyContent: "space-between", alignItems: "center", paddingHorizontal: 2 }}>
              <Button
                accessible={true}
                accessibilityLabel="Previous Track"
                hoverStyle={{ backgroundColor: circleOffBg() }}
                activeStyle={{ opacity: 0.7 }}
                style={{
                  width: 32,
                  height: 32,
                  borderRadius: 16,
                  backgroundColor: "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
                onPress={() => stepTrack(-1)}
              >
                <Image src={iconPrev(fg())} style={{ width: 17, height: 17 }} />
              </Button>
              <Button
                accessible={true}
                accessibilityLabel="Play or Pause"
                hoverStyle={{ backgroundColor: circleOffBg() }}
                activeStyle={{ opacity: 0.7 }}
                style={{
                  width: 36,
                  height: 36,
                  borderRadius: 18,
                  backgroundColor: "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
                onPress={togglePlay}
              >
                <Image
                  src={playing() ? iconPause(fg()) : iconPlay(fg())}
                  style={{ width: 20, height: 20 }}
                />
              </Button>
              <Button
                accessible={true}
                accessibilityLabel="Next Track"
                hoverStyle={{ backgroundColor: circleOffBg() }}
                activeStyle={{ opacity: 0.7 }}
                style={{
                  width: 32,
                  height: 32,
                  borderRadius: 16,
                  backgroundColor: "transparent",
                  alignItems: "center",
                  justifyContent: "center",
                }}
                onPress={() => stepTrack(1)}
              >
                <Image src={iconNext(fg())} style={{ width: 17, height: 17 }} />
              </Button>
            </View>
          </View>
        </View>

        {/* Row 2: Left (Rotation Lock + Dark/Light + Focus Pill) | Right (Brightness + Volume Vertical Sliders) */}
        <View style={{ flexDirection: "row", gap: 12, height: 136 }}>
          <View style={{ flex: 1, flexDirection: "column", justifyContent: "space-between", gap: 12 }}>
            <View style={{ flexDirection: "row", gap: 12, height: 62 }}>
              <View
                accessible={true}
                role="button"
                accessibilityLabel="Rotation Lock"
                style={{
                  flex: 1,
                  height: 62,
                  borderRadius: 18,
                  backgroundColor: rotationLocked() ? activeTileBg() : moduleBg(),
                  alignItems: "center",
                  justifyContent: "center",
                }}
                onPress={() => rotationLocked.set(!rotationLocked())}
              >
                <Image
                  src={iconRotateLock(rotationLocked() ? (isPixel() ? "#021006" : "#FF3B30") : fg())}
                  style={{ width: 24, height: 24 }}
                />
              </View>

              <View
                accessible={true}
                role="button"
                accessibilityLabel={isLight() ? "Switch to Dark Mode" : "Switch to Light Mode"}
                style={{
                  flex: 1,
                  height: 62,
                  borderRadius: 18,
                  backgroundColor: isLight() ? activeTileBg() : moduleBg(),
                  alignItems: "center",
                  justifyContent: "center",
                }}
                onPress={toggleTheme}
              >
                <Image
                  src={iconAppearance(isLight() ? "#0A84FF" : fg())}
                  style={{ width: 24, height: 24 }}
                />
              </View>
            </View>

            {/* Focus / Do Not Disturb Pill */}
            <View
              accessible={true}
              role="button"
              accessibilityLabel="Focus"
              style={{
                width: "100%",
                height: 62,
                borderRadius: 18,
                backgroundColor: focusOn() ? activeTileBg() : moduleBg(),
                paddingHorizontal: 12,
                flexDirection: "row",
                alignItems: "center",
                gap: 10,
              }}
              onPress={() => focusOn.set(!focusOn())}
            >
              <View
                style={{
                  width: 34,
                  height: 34,
                  borderRadius: 17,
                  backgroundColor: focusOn() ? (isPixel() ? "#021006" : "#5E5CE6") : circleOffBg(),
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Image
                  src={iconMoon(focusOn() ? (isPixel() ? "#00FF41" : "#ffffff") : fg())}
                  style={{ width: 17, height: 17 }}
                />
              </View>
              <View style={{ flex: 1, minWidth: 0 }}>
                <Text
                  numberOfLines={1}
                  style={{
                    fontSize: 13,
                    fontWeight: "600",
                    color: focusOn() ? "#0f172a" : fg(),
                  }}
                >
                  {focusOn() ? "Do Not Disturb" : "Focus"}
                </Text>
                <Text
                  numberOfLines={1}
                  style={{
                    fontSize: 11,
                    fontWeight: "500",
                    color: focusOn() ? "#475569" : muted(),
                  }}
                >
                  {focusOn() ? "On" : "Off"}
                </Text>
              </View>
            </View>
          </View>

          {/* Dual iPadOS Vertical Sliders: Brightness & Volume */}
          <View style={{ flex: 1, flexDirection: "row", gap: 12, height: 136 }}>
            {/* Brightness Vertical Pill */}
            <View
              accessible={true}
              role="button"
              accessibilityLabel={`Brightness ${Math.round(brightness() * 100)}%`}
              style={{
                flex: 1,
                height: SLIDER_H,
                borderRadius: 20,
                backgroundColor: sliderTrackBg(),
                overflow: "hidden",
                justifyContent: "flex-end",
              }}
              onPressDown={(ev?: SliderEvent) => {
                activeSlider = "brightness";
                updateSliderFromEvent("brightness", ev);
              }}
              onMouseMove={(ev?: SliderEvent) => {
                if (activeSlider === "brightness") updateSliderFromEvent("brightness", ev);
              }}
              onPressUp={() => {
                activeSlider = null;
              }}
            >
              <View
                style={{
                  width: "100%",
                  height: Math.round(brightness() * SLIDER_H),
                  backgroundColor: sliderFillBg(),
                }}
              />
              <View
                style={{
                  position: "absolute",
                  bottom: 14,
                  left: 0,
                  right: 0,
                  alignItems: "center",
                }}
              >
                <Image
                  src={iconSun(brightness() > 0.22 ? (isPixel() ? "#021006" : "#475569") : fg())}
                  style={{ width: 22, height: 22 }}
                />
              </View>
            </View>

            {/* Volume Vertical Pill */}
            <View
              accessible={true}
              role="button"
              accessibilityLabel={`Volume ${Math.round(volume() * 100)}%`}
              style={{
                flex: 1,
                height: SLIDER_H,
                borderRadius: 20,
                backgroundColor: sliderTrackBg(),
                overflow: "hidden",
                justifyContent: "flex-end",
              }}
              onPressDown={(ev?: SliderEvent) => {
                activeSlider = "volume";
                updateSliderFromEvent("volume", ev, true);
              }}
              onMouseMove={(ev?: SliderEvent) => {
                if (activeSlider === "volume") updateSliderFromEvent("volume", ev, false);
              }}
              onPressUp={() => {
                activeSlider = null;
                sendVolumeThrottled(volume(), true);
              }}
            >
              <View
                style={{
                  width: "100%",
                  height: Math.round(volume() * SLIDER_H),
                  backgroundColor: sliderFillBg(),
                }}
              />
              <View
                style={{
                  position: "absolute",
                  bottom: 14,
                  left: 0,
                  right: 0,
                  alignItems: "center",
                }}
              >
                <Image
                  src={iconVolume(
                    volume() > 0.22 ? (isPixel() ? "#021006" : "#475569") : fg(),
                    volume() < 0.04,
                  )}
                  style={{ width: 22, height: 22 }}
                />
              </View>
            </View>
          </View>
        </View>

        {/* Row 3: 5 iPadOS Bottom Utility Tiles (Rotate, Night Shift, Virtual Keyboard, Activity, Settings) */}
        <View style={{ flexDirection: "row", gap: 10, height: 64 }}>
          <View
            accessible={true}
            role="button"
            accessibilityLabel={`Rotate display, currently ${shellDisplay()?.rotation ?? 0} degrees`}
            style={{
              flex: 1,
              height: 64,
              borderRadius: 18,
              backgroundColor: moduleBg(),
              alignItems: "center",
              justifyContent: "center",
              opacity: rotationLocked() ? 0.45 : 1,
            }}
            onPress={rotateDisplay}
          >
            <Image src={iconRotateDisplay(fg())} style={{ width: 22, height: 22 }} />
          </View>

          <View
            accessible={true}
            role="button"
            accessibilityLabel="Night Shift"
            style={{
              flex: 1,
              height: 64,
              borderRadius: 18,
              backgroundColor: nightShiftOn() ? activeTileBg() : moduleBg(),
              alignItems: "center",
              justifyContent: "center",
            }}
            onPress={() => nightShiftOn.set(!nightShiftOn())}
          >
            <Image
              src={iconNightShift(nightShiftOn() ? (isPixel() ? "#021006" : "#FF9F0A") : fg())}
              style={{ width: 22, height: 22 }}
            />
          </View>

          <View
            accessible={true}
            role="button"
            accessibilityLabel="Virtual Keyboard"
            style={{
              flex: 1,
              height: 64,
              borderRadius: 18,
              backgroundColor: props.keyboardOpen?.() ? activeTileBg() : moduleBg(),
              alignItems: "center",
              justifyContent: "center",
            }}
            onPress={() => {
              const willOpen = !(props.keyboardOpen?.() ?? false);
              props.onToggleKeyboard?.();
              if (willOpen) props.onClose();
            }}
          >
            <Image
              src={iconKeyboard(
                props.keyboardOpen?.() ? (isPixel() ? "#021006" : "#0A84FF") : fg(),
              )}
              style={{ width: 23, height: 23 }}
            />
          </View>

          <View
            accessible={true}
            role="button"
            accessibilityLabel="Open Activity Monitor"
            style={{
              flex: 1,
              height: 64,
              borderRadius: 18,
              backgroundColor: moduleBg(),
              alignItems: "center",
              justifyContent: "center",
            }}
            onPress={() => {
              const target = activityApp();
              if (target) props.onLaunchApp(target);
              else props.onClose();
            }}
          >
            <Image src={iconActivity(fg())} style={{ width: 22, height: 22 }} />
          </View>

          <View
            accessible={true}
            role="button"
            accessibilityLabel="Open System Settings"
            style={{
              flex: 1,
              height: 64,
              borderRadius: 18,
              backgroundColor: moduleBg(),
              alignItems: "center",
              justifyContent: "center",
            }}
            onPress={() => {
              const target = settingsApp();
              if (target) props.onLaunchApp(target);
              else props.onClose();
            }}
          >
            <Image src={iconSettings(fg())} style={{ width: 22, height: 22 }} />
          </View>
        </View>
      </View>
      </If>
    </Window>
  );
}
