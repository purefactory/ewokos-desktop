import {
  ACCENT_LIST,
  AR_TINTS,
  type ArTintSpec,
  DEFAULT_AR_TINT,
  DEFAULT_THEME_PREFS,
  evictResolvedTheme,
  fetchResolvedTheme,
  getResolvedTheme,
  GLASS_TINTS,
  type GlassStyle,
  type GlassTintId,
  glassTintById,
  loadThemeCatalog,
  normalizeHexColor,
  registerResolvedTheme,
  resolveTokens,
  THEME_LIST,
  type ThemeCatalogEntry,
} from "./shared/theme";
import {
  PHOTO_WALLPAPERS,
  STUDIO_WALLPAPERS,
  WALLPAPERS,
  wallpaperById,
  type WallpaperPreset,
} from "./shared/wallpapers";

export {
  AR_TINTS,
  DEFAULT_AR_TINT,
  evictResolvedTheme,
  fetchResolvedTheme,
  getResolvedTheme,
  GLASS_TINTS,
  glassTintById,
  loadThemeCatalog,
  normalizeHexColor,
  PHOTO_WALLPAPERS,
  registerResolvedTheme,
  resolveTokens,
  STUDIO_WALLPAPERS,
  WALLPAPERS,
  wallpaperById,
  type ArTintSpec,
  type GlassStyle,
  type GlassTintId,
  type ThemeCatalogEntry,
  type WallpaperPreset,
};
export const THEMES = THEME_LIST;
export const ACCENTS = ACCENT_LIST;

export type SectionId =
  | "wifi"
  | "bluetooth"
  | "general"
  | "appearance"
  | "dock"
  | "display"
  | "wallpaper"
  | "keyboard"
  | "about";
export type DockMode = "show" | "auto-hide" | "hidden";

export interface SystemPrefs {
  theme: string;
  accent: string;
  arTint: string;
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
  wifiEnabled: boolean;
  wifiNetwork: string;
  bluetoothEnabled: boolean;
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
  isPixel: boolean;
  isFluent: boolean;
  cardRadius: number;
  controlRadius: number;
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
  onAccent: string;
  rowHover: string;
  navActive: string;
}

export const DEFAULT_PREFS: SystemPrefs = {
  ...DEFAULT_THEME_PREFS,
  arTint: DEFAULT_AR_TINT,
  wallpaperPreset: "starwars",
  wallpaperFit: "cover",
  showDesktopTitle: true,
  desktopTitle: "EwokOS",
  desktopSubtitle: "A long time ago in a galaxy far, far away…",
  menuBarStyle: "auto",
  dockStyle: "auto",
  dockMode: "show",
  wifiEnabled: true,
  wifiNetwork: "EwokNet-5G",
  bluetoothEnabled: true,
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
  wifi: badge(
    "#0A84FF",
    "#0066D6",
    `<path d="M6.2 12.2a11.5 11.5 0 0 1 15.6 0M9 15.2a7.5 7.5 0 0 1 10 0M11.8 18.2a3.5 3.5 0 0 1 4.4 0" fill="none" stroke="#fff" stroke-width="1.9" stroke-linecap="round"/><circle cx="14" cy="21" r="1.4" fill="#fff"/>`,
  ),
  bluetooth: badge(
    "#007AFF",
    "#0055D4",
    `<path d="M10.5 9.8 18 17.2 14 21V7l4 3.8-7.5 7.4" fill="none" stroke="#fff" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/>`,
  ),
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
    "#0A84FF",
    "#32ADE6",
    `<rect x="5.5" y="6.5" width="17" height="11.5" rx="2" fill="none" stroke="#fff" stroke-width="1.8"/>` +
      `<path d="M10.5 21.5h7M14 18v3.5" stroke="#fff" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  keyboard: badge(
    "#8E8E93",
    "#636366",
    `<rect x="4.5" y="8" width="19" height="12" rx="2.5" fill="none" stroke="#fff" stroke-width="1.7"/>` +
      `<path d="M8 12h1.5M11.5 12h1.5M15 12h1.5M18.5 12H20M9.5 16h9" stroke="#fff" stroke-width="1.7" stroke-linecap="round"/>`,
  ),
  general: badge(
    "#8E8E93",
    "#636366",
    `<circle cx="14" cy="14" r="5.2" fill="none" stroke="#fff" stroke-width="2.2" stroke-dasharray="3.2 2.2"/>` +
      `<circle cx="14" cy="14" r="2.1" fill="#fff"/>`,
  ),
  about: badge(
    "#64748B",
    "#475569",
    `<circle cx="14" cy="14" r="7.5" fill="none" stroke="#fff" stroke-width="1.8"/><circle cx="14" cy="10.2" r="1.2" fill="#fff"/><path d="M14 13v5.2" stroke="#fff" stroke-width="2" stroke-linecap="round"/>`,
  ),
};

const greenBadge = (glyph: string) =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 28 28">` +
      `<rect x="1" y="1" width="26" height="26" rx="7" fill="#072812" stroke="#00FF41" stroke-opacity="0.65" stroke-width="1.2"/>${glyph}</svg>`,
  )}`;

export const NAV_ICONS_GREEN: Record<SectionId, string> = {
  wifi: greenBadge(
    `<path d="M6.2 12.2a11.5 11.5 0 0 1 15.6 0M9 15.2a7.5 7.5 0 0 1 10 0M11.8 18.2a3.5 3.5 0 0 1 4.4 0" fill="none" stroke="#00FF41" stroke-width="1.9" stroke-linecap="round"/><circle cx="14" cy="21" r="1.4" fill="#00FF41"/>`,
  ),
  bluetooth: greenBadge(
    `<path d="M10.5 9.8 18 17.2 14 21V7l4 3.8-7.5 7.4" fill="none" stroke="#00FF41" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/>`,
  ),
  appearance: greenBadge(
    `<circle cx="14" cy="14" r="7" fill="none" stroke="#00FF41" stroke-width="2"/><path d="M14 7a7 7 0 0 1 0 14z" fill="#00FF41"/>`,
  ),
  wallpaper: greenBadge(
    `<rect x="6" y="7" width="16" height="14" rx="2.5" fill="none" stroke="#00FF41" stroke-width="1.8"/>` +
      `<circle cx="11" cy="11.5" r="1.6" fill="#00FF41"/>` +
      `<path d="M7.5 18.5l4.2-4.2 3.2 3.1 2.2-2.2 3.4 3.3" stroke="#00FF41" stroke-width="1.7" fill="none" stroke-linecap="round" stroke-linejoin="round"/>`,
  ),
  dock: greenBadge(
    `<rect x="5" y="6" width="18" height="16" rx="3" fill="none" stroke="#00FF41" stroke-width="1.8"/>` +
      `<rect x="8" y="17" width="12" height="2.6" rx="1.3" fill="#00FF41"/>`,
  ),
  display: greenBadge(
    `<rect x="5.5" y="6.5" width="17" height="11.5" rx="2" fill="none" stroke="#00FF41" stroke-width="1.8"/>` +
      `<path d="M10.5 21.5h7M14 18v3.5" stroke="#00FF41" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
  keyboard: greenBadge(
    `<rect x="4.5" y="8" width="19" height="12" rx="2.5" fill="none" stroke="#00FF41" stroke-width="1.7"/>` +
      `<path d="M8 12h1.5M11.5 12h1.5M15 12h1.5M18.5 12H20M9.5 16h9" stroke="#00FF41" stroke-width="1.7" stroke-linecap="round"/>`,
  ),
  general: greenBadge(
    `<circle cx="14" cy="14" r="5.2" fill="none" stroke="#00FF41" stroke-width="2.2" stroke-dasharray="3.2 2.2"/>` +
      `<circle cx="14" cy="14" r="2.1" fill="#00FF41"/>`,
  ),
  about: greenBadge(
    `<circle cx="14" cy="14" r="7.5" fill="none" stroke="#00FF41" stroke-width="1.8"/><circle cx="14" cy="10.2" r="1.2" fill="#00FF41"/><path d="M14 13v5.2" stroke="#00FF41" stroke-width="2" stroke-linecap="round"/>`,
  ),
};

const fluentBadge = (glyph: string) =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 28 28">${glyph}</svg>`,
  )}`;

export const NAV_ICONS_FLUENT: Record<SectionId, string> = {
  wifi: fluentBadge(
    `<path d="M5.5 11.8a12.5 12.5 0 0 1 17 0M8.6 15a8 8 0 0 1 10.8 0M11.6 18.2a3.8 3.8 0 0 1 4.8 0" fill="none" stroke="#F3F3F3" stroke-width="1.65" stroke-linecap="round"/><circle cx="14" cy="21.4" r="1.35" fill="#60CDFF"/>`,
  ),
  bluetooth: fluentBadge(
    `<path d="M10.2 9.4 18.2 17.4 14 21.6V6.4l4.2 4.2-8 8" fill="none" stroke="#F3F3F3" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round"/>`,
  ),
  appearance: fluentBadge(
    `<circle cx="14" cy="14" r="7.5" fill="none" stroke="#F3F3F3" stroke-width="1.65"/><path d="M14 6.5a7.5 7.5 0 0 1 0 15z" fill="#60CDFF"/>`,
  ),
  wallpaper: fluentBadge(
    `<rect x="5.2" y="6.5" width="17.6" height="15" rx="2.4" fill="none" stroke="#F3F3F3" stroke-width="1.65"/>` +
      `<circle cx="10.5" cy="11.4" r="1.5" fill="#60CDFF"/>` +
      `<path d="M6.8 19.2l4.5-4.5 3.3 3.2 2.4-2.4 3.8 3.7" stroke="#F3F3F3" stroke-width="1.55" fill="none" stroke-linecap="round" stroke-linejoin="round"/>`,
  ),
  dock: fluentBadge(
    `<rect x="4.8" y="6" width="18.4" height="16" rx="2.6" fill="none" stroke="#F3F3F3" stroke-width="1.65"/>` +
      `<rect x="8.2" y="17.6" width="11.6" height="2.4" rx="1.2" fill="#60CDFF"/>`,
  ),
  display: fluentBadge(
    `<rect x="5" y="6.2" width="18" height="12" rx="2" fill="none" stroke="#F3F3F3" stroke-width="1.65"/>` +
      `<path d="M10.2 21.8h7.6M14 18.2v3.6" stroke="#F3F3F3" stroke-width="1.65" stroke-linecap="round"/>`,
  ),
  keyboard: fluentBadge(
    `<rect x="4.2" y="7.8" width="19.6" height="12.4" rx="2.4" fill="none" stroke="#F3F3F3" stroke-width="1.65"/>` +
      `<path d="M7.8 12h1.6M11.4 12h1.6M15 12h1.6M18.6 12h1.6M9.2 16.2h9.6" stroke="#F3F3F3" stroke-width="1.55" stroke-linecap="round"/>`,
  ),
  general: fluentBadge(
    `<circle cx="14" cy="14" r="5.8" fill="none" stroke="#F3F3F3" stroke-width="1.8" stroke-dasharray="3.2 2.4"/>` +
      `<circle cx="14" cy="14" r="2.2" fill="#60CDFF"/>`,
  ),
  about: fluentBadge(
    `<circle cx="14" cy="14" r="7.8" fill="none" stroke="#F3F3F3" stroke-width="1.65"/><circle cx="14" cy="10" r="1.2" fill="#60CDFF"/><path d="M14 13v5.4" stroke="#F3F3F3" stroke-width="1.8" stroke-linecap="round"/>`,
  ),
};

export const FLUENT_SECTION_TITLES: Record<SectionId, string> = {
  wifi: "Network & internet",
  bluetooth: "Bluetooth & devices",
  general: "System",
  appearance: "Personalization",
  dock: "Taskbar",
  display: "Display",
  wallpaper: "Background",
  keyboard: "Time & language",
  about: "About",
};

export interface SectionGroup {
  id: string;
  items: Array<{ id: SectionId; label: string }>;
}

// Canonical Apple macOS (Sonoma/Sequoia) System Settings sidebar order:
// Wi-Fi -> Bluetooth -> General -> Appearance -> Desktop & Dock -> Displays -> Wallpaper -> Keyboard -> About
export const SECTION_GROUPS: readonly SectionGroup[] = [
  {
    id: "connectivity",
    items: [
      { id: "wifi", label: "Wi-Fi" },
      { id: "bluetooth", label: "Bluetooth" },
    ],
  },
  {
    id: "system",
    items: [
      { id: "general", label: "General" },
      { id: "appearance", label: "Appearance" },
      { id: "dock", label: "Desktop & Dock" },
      { id: "display", label: "Displays" },
      { id: "wallpaper", label: "Wallpaper" },
    ],
  },
  {
    id: "devices",
    items: [
      { id: "keyboard", label: "Keyboard" },
      { id: "about", label: "About" },
    ],
  },
];

export const SECTIONS: Array<{ id: SectionId; label: string }> = SECTION_GROUPS.flatMap(
  (g) => g.items,
);

export function paletteFor(themeId: string, accent: string, glassTint?: string): Palette {
  const t = resolveTokens({
    theme: themeId,
    accent,
    glassTint: glassTint as GlassTintId | undefined,
  });
  const isFluent = t["--ui-style"] === "fluent" || themeId === "windows-11-dark";
  return {
    isLight: t["--is-light"],
    isGlass: t["--is-glass"],
    isPixel: t["--is-pixel"],
    isFluent,
    cardRadius: t["--radius-card"],
    controlRadius: t["--radius-control"],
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
    onAccent: t["--text-on-accent"],
    rowHover: t["--bg-hover"],
    navActive: t["--bg-active"],
  };
}
