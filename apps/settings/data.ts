import {
  ACCENT_LIST,
  DEFAULT_THEME_PREFS,
  GLASS_TINTS,
  type GlassStyle,
  type GlassTintId,
  glassTintById,
  resolveTokens,
  THEME_LIST,
} from "./shared/theme";
import {
  PHOTO_WALLPAPERS,
  STUDIO_WALLPAPERS,
  WALLPAPERS,
  wallpaperById,
  type WallpaperPreset,
} from "./shared/wallpapers";

export {
  GLASS_TINTS,
  glassTintById,
  PHOTO_WALLPAPERS,
  STUDIO_WALLPAPERS,
  WALLPAPERS,
  wallpaperById,
  type GlassStyle,
  type GlassTintId,
  type WallpaperPreset,
};
export const THEMES = THEME_LIST;
export const ACCENTS = ACCENT_LIST;

export type SectionId = "appearance" | "wallpaper" | "dock" | "display" | "general";
export type DockMode = "show" | "auto-hide" | "hidden";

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
  dockMode: DockMode;
  glassStyle: GlassStyle;
  glassRadius: number;
  glassTint: GlassTintId;
}

export interface DisplayInfo {
  width?: number;
  height?: number;
  physicalWidth?: number;
  physicalHeight?: number;
  scale?: number;
  shape?: string;
  radius?: number;
  safe?: { x: number; y: number; width: number; height: number };
}

export interface ResolutionPreset {
  id: string;
  width: number;
  height: number;
  label: string;
  detail: string;
  aspect: string;
}

export const RESOLUTION_PRESETS: readonly ResolutionPreset[] = [
  { id: "2752x2064", width: 2752, height: 2064, label: 'iPad Pro 13" Full Panel', detail: "1376 × 1032 pt @2x · native panel · default", aspect: "4:3" },
  { id: "2752x2000", width: 2752, height: 2000, label: 'iPad Pro 13" Windowed', detail: "1376 × 1000 pt @2x · fits with titlebar", aspect: "1.376:1" },
  { id: "2736x1260", width: 2736, height: 1260, label: "iPhone Landscape", detail: "1368 × 630 pt @2x · iPhone Air fullscreen", aspect: "19.5:9" },
  { id: "1260x2736", width: 1260, height: 2736, label: "iPhone Portrait", detail: "630 × 1368 pt @2x · iPhone Air fullscreen", aspect: "9:19.5" },
  { id: "2560x1440", width: 2560, height: 1440, label: "QHD Widescreen", detail: "1280 × 720 pt @2x · 2K display", aspect: "16:9" },
  { id: "1920x1200", width: 1920, height: 1200, label: "WUXGA Desktop", detail: "1280 × 800 pt @1.5x · balanced workspace", aspect: "16:10" },
  { id: "1920x1080", width: 1920, height: 1080, label: "Full HD 1080p", detail: "1280 × 720 pt @1.5x · standard 16:9", aspect: "16:9" },
  { id: "1600x1000", width: 1600, height: 1000, label: "MacBook Compact", detail: "1067 × 667 pt @1.5x · crisp windowed", aspect: "16:10" },
  { id: "1440x900", width: 1440, height: 900, label: "Compact WXGA+", detail: "1440 × 900 pt @1x · fast software blit", aspect: "16:10" },
  { id: "1280x800", width: 1280, height: 800, label: "HD Lightweight", detail: "1280 × 800 pt @1x · lowest memory", aspect: "16:10" },
  { id: "1024x768", width: 1024, height: 768, label: "Classic XGA", detail: "1024 × 768 pt @1x · compact 4:3", aspect: "4:3" },
] as const;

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
  isGlass: boolean;
  bg: string;
  titlebar: string;
  sidebar: string;
  card: string;
  surface: string;
  control: string;
  controlHover: string;
  hairline: string;
  outerBorder: string;
  text: string;
  secondary: string;
  muted: string;
  accent: string;
  rowHover: string;
  navActive: string;
}

export const DEFAULT_PREFS: SystemPrefs = {
  ...DEFAULT_THEME_PREFS,
  wallpaperPreset: "starwars",
  wallpaperFit: "cover",
  showDesktopTitle: true,
  desktopTitle: "EwokOS",
  desktopSubtitle: "A long time ago in a galaxy far, far away…",
  menuBarStyle: "auto",
  dockStyle: "auto",
  dockMode: "show",
};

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

export function paletteFor(themeId: string, accent: string, glassTint?: string): Palette {
  const t = resolveTokens({
    theme: themeId,
    accent,
    glassTint: glassTint as GlassTintId | undefined,
  });
  return {
    isLight: t["--is-light"],
    isGlass: t["--is-glass"],
    bg: t["--bg-window"],
    titlebar: t["--bg-titlebar"],
    sidebar: t["--bg-sidebar"],
    card: t["--bg-card"],
    surface: t["--bg-surface"],
    control: t["--bg-control"],
    controlHover: t["--bg-control-hover"],
    hairline: t["--border-hairline"],
    outerBorder: t["--border-inner"],
    text: t["--text-primary"],
    secondary: t["--text-secondary"],
    muted: t["--text-muted"],
    accent: t["--color-accent"],
    rowHover: t["--bg-hover"],
    navActive: t["--bg-active"],
  };
}
