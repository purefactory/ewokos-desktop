export type SectionId = "appearance" | "wallpaper" | "dock" | "display" | "general";

export interface SystemPrefs {
  theme: string;
  accent: string;
  wallpaperPreset: string;
  wallpaperFit: "cover" | "contain" | "fill";
  showDesktopTitle: boolean;
  desktopTitle: string;
  desktopSubtitle: string;
  menuBarStyle: "auto" | "dark" | "light";
  dockStyle: "auto" | "dark" | "light";
}

export interface DisplayInfo {
  width?: number;
  height?: number;
  shape?: string;
  radius?: number;
  safe?: { x: number; y: number; width: number; height: number };
}

export interface GpuInfo {
  ok?: boolean;
  deskVersion?: string;
  g2dAvailable?: boolean;
  g2dAccel?: boolean;
  pgl3dAvailable?: boolean;
  gpuVersion?: number;
  clockMHz?: number;
  subsurfaceSupported?: boolean;
  swapchainSupported?: boolean;
}

export interface FontsConfig {
  version?: number;
  default?: string;
  roles?: Record<string, string>;
  families?: Array<{ name: string; label?: string; file: string; fallback?: string[] }>;
}

export interface Palette {
  isLight: boolean;
  bg: string;
  sidebar: string;
  card: string;
  surface: string;
  control: string;
  controlHover: string;
  hairline: string;
  text: string;
  secondary: string;
  muted: string;
  accent: string;
  rowHover: string;
  navActive: string;
}

export const DEFAULT_PREFS: SystemPrefs = {
  theme: "macos-dark",
  accent: "#0a84ff",
  wallpaperPreset: "starwars",
  wallpaperFit: "cover",
  showDesktopTitle: true,
  desktopTitle: "EwokOS",
  desktopSubtitle: "A long time ago in a galaxy far, far away…",
  menuBarStyle: "auto",
  dockStyle: "auto",
};

export const THEMES = [
  { id: "macos-dark", label: "Dark", sub: "Graphite", chrome: "#24272e", body: "#16171b", accent: "#0a84ff" },
  { id: "apple-light", label: "Light", sub: "Silver", chrome: "#eceef3", body: "#f5f6f8", accent: "#007aff" },
  { id: "midnight-ocean", label: "Midnight", sub: "Sapphire", chrome: "#182740", body: "#0e1729", accent: "#38bdf8" },
  { id: "emerald-noir", label: "Emerald", sub: "Forest", chrome: "#162a25", body: "#0d1a17", accent: "#34d399" },
] as const;

export const ACCENTS = [
  { id: "#0a84ff", label: "Blue" },
  { id: "#af52de", label: "Purple" },
  { id: "#fa2d55", label: "Pink" },
  { id: "#ff9f0a", label: "Orange" },
  { id: "#30d158", label: "Green" },
  { id: "#5ac8fa", label: "Teal" },
] as const;

export const WALLPAPERS = [
  { id: "starwars", label: "Tatooine Sunset", sub: "Built-in Photo", top: "#1b2436", mid: "#6e463b", bot: "#c77d48" },
  { id: "deep-space", label: "Deep Space", sub: "Obsidian Studio", top: "#090d16", mid: "#13203a", bot: "#1c3158" },
  { id: "aurora-night", label: "Aurora Night", sub: "Nordic Teal", top: "#071819", mid: "#0f3336", bot: "#1a5659" },
  { id: "silver-mist", label: "Silver Mist", sub: "Light Studio", top: "#dce5f4", mid: "#e6ecf6", bot: "#f1f4f9" },
  { id: "ocean-dusk", label: "Ocean Dusk", sub: "Indigo Violet", top: "#10162b", mid: "#241d46", bot: "#3a2968" },
] as const;

export const TITLE_PRESETS = [
  { id: "ewokos", label: "Classic", title: "EwokOS", subtitle: "A long time ago in a galaxy far, far away…" },
  { id: "studio", label: "Studio", title: "EwokOS Desktop", subtitle: "AArch64 Micro-Kernel · Desk Protocol v1.1" },
  { id: "minimal", label: "Minimal", title: "EwokOS", subtitle: "" },
] as const;

const badge = (bg1: string, bg2: string, glyph: string) =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 28 28">` +
      `<defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="${bg1}"/><stop offset="1" stop-color="${bg2}"/></linearGradient></defs>` +
      `<rect x="1" y="1" width="26" height="26" rx="7" fill="url(#g)"/>${glyph}</svg>`,
  )}`;

export const NAV_ICONS: Record<SectionId, string> = {
  appearance: badge(
    "#0A84FF",
    "#5E5CE6",
    `<circle cx="14" cy="14" r="7" fill="none" stroke="#fff" stroke-width="2"/><path d="M14 7a7 7 0 0 1 0 14z" fill="#fff"/>`,
  ),
  wallpaper: badge(
    "#32ADE6",
    "#007AFF",
    `<rect x="6" y="7" width="16" height="14" rx="2.5" fill="none" stroke="#fff" stroke-width="1.8"/>` +
      `<circle cx="11" cy="11.5" r="1.6" fill="#fff"/>` +
      `<path d="M7.5 18.5l4.2-4.2 3.2 3.1 2.2-2.2 3.4 3.3" stroke="#fff" stroke-width="1.7" fill="none" stroke-linecap="round" stroke-linejoin="round"/>`,
  ),
  dock: badge(
    "#5E5CE6",
    "#AF52DE",
    `<rect x="5" y="6" width="18" height="16" rx="3" fill="none" stroke="#fff" stroke-width="1.8"/>` +
      `<rect x="8" y="17" width="12" height="2.6" rx="1.3" fill="#fff"/>`,
  ),
  display: badge(
    "#FF9F0A",
    "#FF6B00",
    `<rect x="5.5" y="6.5" width="17" height="11.5" rx="2" fill="none" stroke="#fff" stroke-width="1.8"/>` +
      `<path d="M10.5 21.5h7M14 18v3.5" stroke="#fff" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  general: badge(
    "#8E8E93",
    "#636366",
    `<circle cx="14" cy="14" r="5.2" fill="none" stroke="#fff" stroke-width="2.2" stroke-dasharray="3.2 2.2"/>` +
      `<circle cx="14" cy="14" r="2.1" fill="#fff"/>`,
  ),
};

export const SECTIONS: Array<{ id: SectionId; label: string }> = [
  { id: "appearance", label: "Appearance" },
  { id: "wallpaper", label: "Wallpaper" },
  { id: "dock", label: "Desktop & Dock" },
  { id: "display", label: "Display & Fonts" },
  { id: "general", label: "General" },
];

export function paletteFor(themeId: string, accent: string): Palette {
  if (themeId === "apple-light") {
    return {
      isLight: true,
      bg: "#f2f3f7",
      sidebar: "#e7e9ef",
      card: "#ffffff",
      surface: "#e5e7ee",
      control: "#dfe2ea",
      controlHover: "#d4d8e2",
      hairline: "#d6d8e0",
      text: "#1d1d1f",
      secondary: "#5b5d66",
      muted: "#848791",
      accent,
      rowHover: "#0000000a",
      navActive: "#00000014",
    };
  }
  if (themeId === "midnight-ocean") {
    return {
      isLight: false,
      bg: "#0d1526",
      sidebar: "#111c33",
      card: "#162440",
      surface: "#1d2f52",
      control: "#243963",
      controlHover: "#2e487a",
      hairline: "#233659",
      text: "#f0f7ff",
      secondary: "#94acc9",
      muted: "#657d9e",
      accent,
      rowHover: "#ffffff0d",
      navActive: "#38bdf826",
    };
  }
  if (themeId === "emerald-noir") {
    return {
      isLight: false,
      bg: "#0c1714",
      sidebar: "#10201c",
      card: "#152924",
      surface: "#1c362f",
      control: "#224239",
      controlHover: "#2b5247",
      hairline: "#203b34",
      text: "#ecfdf5",
      secondary: "#90b5a8",
      muted: "#608578",
      accent,
      rowHover: "#ffffff0d",
      navActive: "#34d39926",
    };
  }
  return {
    isLight: false,
    bg: "#161619",
    sidebar: "#1d1d21",
    card: "#232328",
    surface: "#2c2c32",
    control: "#34343c",
    controlHover: "#42424c",
    hairline: "#2f2f36",
    text: "#f5f5f7",
    secondary: "#9a9aa3",
    muted: "#686872",
    accent,
    rowHover: "#ffffff0d",
    navActive: "#ffffff18",
  };
}
