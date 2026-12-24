// EwokOS Unified CSS Token Theme System (Single Source of Truth)
//
// Shared automatically across every NSH app via `./shared/theme`.
// Window chrome tokens (--win-radius, --win-titlebar-h, --win-border-w,
// --win-pad-x, --traffic-size) match `deploy/themes/*.json` and `deskd` 1:1.

import { host, signal } from "nsh";

export type ThemeId =
  | "macos-dark"
  | "apple-light"
  | "midnight-ocean"
  | "emerald-noir"
  | "prism-glass"
  | "ar-green"
  | "windows-11-dark"
  | (string & {});

export interface ThemeCatalogEntry {
  readonly id: string;
  readonly label: string;
  readonly sub: string;
  readonly author?: string;
  readonly version?: string;
  readonly order?: number;
  readonly builtin?: boolean;
  readonly removable?: boolean;
  readonly colorScheme?: "dark" | "light";
  readonly chrome: string;
  readonly body: string;
  readonly accent: string;
  readonly glass: boolean;
  readonly pixel: boolean;
  readonly btnSide?: "left" | "right";
  readonly btnStyle?: "traffic-light" | "caption" | "pill";
  readonly dockStyle?: "floating-pill" | "full-taskbar";
  readonly allowAccentOverride?: boolean;
  readonly extends?: string | null;
}

export interface ThemeChromeSpec {
  readonly btnSide: "left" | "right";
  readonly btnOrder: string;
  readonly btnStyle: "traffic-light" | "caption" | "pill";
  readonly titleAlign: "center" | "left";
  readonly titlebarHeight: number;
  readonly windowRadius: number;
}

export interface ThemeShellSpec {
  readonly dockStyle: "floating-pill" | "full-taskbar";
  readonly dockAlign: "center" | "left";
  readonly dockIndicator: "dot" | "pill-bar";
  readonly dockBg: string;
  readonly dockBorder: string;
  readonly dockRadius: number;
  readonly dockDot: string;
  readonly dockDotActive: string;
  readonly menuBarStyle: "transparent" | "solid" | "none";
  readonly menuBarBg: string;
  readonly menuBarBorder: string;
  readonly taskbarStart?: boolean;
  readonly taskbarTray?: boolean;
  readonly wallpaper?: string;
  readonly desktopTitle?: "auto" | "hidden";
}

export interface ResolvedThemePayload {
  readonly theme: string;
  readonly tokens: ThemeTokens;
  readonly chrome?: ThemeChromeSpec;
  readonly shell?: ThemeShellSpec;
  readonly meta?: ThemeCatalogEntry;
}

export type GlassStyle = "acrylic" | "blur";
export type GlassTintId = "obsidian" | "glacier" | "aurora" | "nebula" | "clear";

export interface ThemePrefs {
  theme: string;
  accent: string;
  arTint?: string;
  glassStyle: GlassStyle;
  glassRadius: number;
  glassTint: GlassTintId;
}

export const DEFAULT_AR_TINT = "#00FF00";

export interface ArTintSpec {
  readonly id: string;
  readonly label: string;
  readonly sub: string;
}

export const AR_TINTS: readonly ArTintSpec[] = [
  { id: "#00FF00", label: "Green", sub: "525 nm · Default" },
  { id: "#FFB000", label: "Amber", sub: "590 nm · Tactical" },
  { id: "#00E5FF", label: "Cyan", sub: "490 nm · Ice HUD" },
  { id: "#3B82FF", label: "Blue", sub: "465 nm · Cobalt" },
  { id: "#FF3B30", label: "Crimson", sub: "635 nm · Night Ops" },
  { id: "#D946EF", label: "Violet", sub: "420 nm · UV Synth" },
  { id: "#F0F6FF", label: "White", sub: "Neutral · Mono" },
] as const;

export function normalizeHexColor(raw: string): string | null {
  const s = raw.trim().replace(/^#/, "");
  if (/^[0-9a-fA-F]{3}$/.test(s)) {
    const r = s[0] + s[0];
    const g = s[1] + s[1];
    const b = s[2] + s[2];
    return `#${(r + g + b).toUpperCase()}`;
  }
  if (/^[0-9a-fA-F]{6}$/.test(s)) {
    return `#${s.toUpperCase()}`;
  }
  return null;
}

export interface GlassTintSpec {
  readonly id: GlassTintId;
  readonly label: string;
  readonly argb: string;
  readonly swatch: string;
  readonly shellBg: string;
}

export const GLASS_TINTS: readonly GlassTintSpec[] = [
  { id: "obsidian", label: "Obsidian", argb: "0x580B101B", swatch: "#162033", shellBg: "#0B101B24" },
  { id: "glacier", label: "Glacier", argb: "0x4C122A44", swatch: "#2563EB", shellBg: "#0E223A20" },
  { id: "aurora", label: "Aurora", argb: "0x4C102E2B", swatch: "#10B981", shellBg: "#0B242120" },
  { id: "nebula", label: "Nebula", argb: "0x5423123A", swatch: "#8B5CF6", shellBg: "#1E103224" },
  { id: "clear", label: "Clear", argb: "0x180F172A", swatch: "#64748B", shellBg: "#0B101B12" },
] as const;

export const THEME_LIST: readonly ThemeCatalogEntry[] = [
  { id: "macos-dark", label: "Dark", sub: "Graphite", builtin: true, removable: false, colorScheme: "dark", chrome: "#24272e", body: "#16171b", accent: "#0a84ff", glass: false, pixel: false, btnSide: "left", btnStyle: "traffic-light", dockStyle: "floating-pill", allowAccentOverride: true },
  { id: "apple-light", label: "Light", sub: "Silver", builtin: true, removable: false, colorScheme: "light", chrome: "#eceef3", body: "#f5f6f8", accent: "#007aff", glass: false, pixel: false, btnSide: "left", btnStyle: "traffic-light", dockStyle: "floating-pill", allowAccentOverride: true },
  { id: "midnight-ocean", label: "Midnight", sub: "Sapphire", builtin: true, removable: false, colorScheme: "dark", chrome: "#182740", body: "#0e1729", accent: "#38bdf8", glass: false, pixel: false, btnSide: "left", btnStyle: "traffic-light", dockStyle: "floating-pill", allowAccentOverride: true },
  { id: "emerald-noir", label: "Emerald", sub: "Forest", builtin: true, removable: false, colorScheme: "dark", chrome: "#162a25", body: "#0d1a17", accent: "#34d399", glass: false, pixel: false, btnSide: "left", btnStyle: "traffic-light", dockStyle: "floating-pill", allowAccentOverride: true },
  { id: "prism-glass", label: "Glass", sub: "Acrylic Blur", builtin: true, removable: false, colorScheme: "dark", chrome: "#1A2B48CC", body: "#0F1D3399", accent: "#38bdf8", glass: true, pixel: false, btnSide: "left", btnStyle: "traffic-light", dockStyle: "floating-pill", allowAccentOverride: true },
  { id: "ar-green", label: "AR Pixel", sub: "Green HUD", builtin: true, removable: false, colorScheme: "dark", chrome: "#001406", body: "#000000", accent: "#00FF41", glass: false, pixel: true, btnSide: "left", btnStyle: "traffic-light", dockStyle: "floating-pill", allowAccentOverride: false },
  { id: "windows-11-dark", label: "Windows 11", sub: "Fluent Dark", builtin: true, removable: false, colorScheme: "dark", chrome: "#202020", body: "#1C1C1C", accent: "#60CDFF", glass: false, pixel: false, btnSide: "right", btnStyle: "caption", dockStyle: "full-taskbar", allowAccentOverride: true },
] as const;

export const ACCENT_LIST = [
  { id: "#0a84ff", label: "Blue" },
  { id: "#af52de", label: "Purple" },
  { id: "#fa2d55", label: "Pink" },
  { id: "#ff9f0a", label: "Orange" },
  { id: "#30d158", label: "Green" },
  { id: "#5ac8fa", label: "Teal" },
] as const;

export const DEFAULT_THEME_PREFS: ThemePrefs = {
  theme: "macos-dark",
  accent: "#0a84ff",
  arTint: DEFAULT_AR_TINT,
  glassStyle: "acrylic",
  glassRadius: 12,
  glassTint: "obsidian",
};

// Shared Prism-grade window geometry metrics in logical points (mirrors deploy/themes/*.json @ 2x)
export const WIN_METRICS = {
  "--win-radius": 10,
  "--win-titlebar-h": 28,
  "--win-border-w": 1,
  "--win-pad-x": 16,
  "--win-pad-y": 14,
  "--traffic-size": 12,
  "--traffic-gap": 8,
  "--radius-card": 10,
  "--radius-control": 8,
  "--radius-pill": 10,
} as const;

export interface ThemeTokens {
  readonly "--is-light": boolean;
  readonly "--is-glass": boolean;
  readonly "--is-pixel": boolean;
  readonly "--ui-style"?: "macos" | "fluent";
  // Geometry & spacing tokens
  readonly "--win-radius": number;
  readonly "--win-titlebar-h": number;
  readonly "--win-border-w": number;
  readonly "--win-pad-x": number;
  readonly "--win-pad-y": number;
  readonly "--traffic-size": number;
  readonly "--traffic-gap": number;
  readonly "--radius-card": number;
  readonly "--radius-control": number;
  readonly "--radius-pill": number;
  // Surface tokens
  readonly "--bg-window": string;
  readonly "--bg-titlebar": string;
  readonly "--bg-sidebar": string;
  readonly "--bg-inspector": string;
  readonly "--bg-card": string;
  readonly "--bg-surface": string;
  readonly "--bg-control": string;
  readonly "--bg-control-hover": string;
  readonly "--bg-control-active": string;
  readonly "--bg-field": string;
  readonly "--bg-zebra": string;
  readonly "--bg-hover": string;
  readonly "--bg-active": string;
  readonly "--bg-stage": string;
  // Border tokens
  readonly "--border-outer": string;
  readonly "--border-inner": string;
  readonly "--border-hairline": string;
  readonly "--border-control": string;
  // Typography tokens
  readonly "--text-primary": string;
  readonly "--text-secondary": string;
  readonly "--text-muted": string;
  readonly "--text-disabled": string;
  readonly "--text-on-accent": string;
  // Semantic accent & status tokens
  readonly "--color-accent": string;
  readonly "--color-accent-soft": string;
  readonly "--color-success": string;
  readonly "--color-success-soft": string;
  readonly "--color-warning": string;
  readonly "--color-warning-soft": string;
  readonly "--color-danger": string;
  readonly "--color-danger-soft": string;
  readonly "--color-icon": string;
  // Compositor backdrop tokens (Desk Protocol v1.2 WIN_SET_BACKDROP)
  readonly "--backdrop-style": "acrylic" | "blur" | "none";
  readonly "--backdrop-radius": number;
  readonly "--backdrop-tint": string;
}

const resolvedThemeCache = new Map<string, ResolvedThemePayload>();
const themeCacheVersion = signal<number>(0);

export function registerResolvedTheme(raw: unknown): ResolvedThemePayload | null {
  if (!raw || typeof raw !== "object") return null;
  const obj = raw as Record<string, unknown>;
  const id = typeof obj.theme === "string" && obj.theme ? obj.theme : "";
  const tokens = obj.tokens as ThemeTokens | undefined;
  if (!id || !tokens || typeof tokens !== "object") return null;
  const payload: ResolvedThemePayload = {
    theme: id,
    tokens,
    chrome: obj.chrome as ThemeChromeSpec | undefined,
    shell: obj.shell as ThemeShellSpec | undefined,
    meta: obj.meta as ThemeCatalogEntry | undefined,
  };
  resolvedThemeCache.set(id, payload);
  themeCacheVersion.set(themeCacheVersion() + 1);
  return payload;
}

export function getResolvedTheme(id: string): ResolvedThemePayload | undefined {
  // Read version signal so reactive views re-evaluate when async resolve completes.
  themeCacheVersion();
  return resolvedThemeCache.get(id);
}

export function evictResolvedTheme(id: string): void {
  if (resolvedThemeCache.delete(id)) {
    themeCacheVersion.set(themeCacheVersion() + 1);
  }
}

export async function loadThemeCatalog(): Promise<ThemeCatalogEntry[]> {
  try {
    const res = (await host.call("ewok.theme.list", {})) as {
      ok?: boolean;
      themes?: ThemeCatalogEntry[];
    } | null;
    if (res?.ok && Array.isArray(res.themes) && res.themes.length > 0) {
      return res.themes;
    }
  } catch {}
  return [...THEME_LIST];
}

export async function fetchResolvedTheme(
  id: string,
  prefs?: Partial<ThemePrefs>,
): Promise<ResolvedThemePayload | null> {
  try {
    const res = (await host.call("ewok.theme.resolve", {
      theme: id,
      ...(prefs?.accent ? { accent: prefs.accent } : {}),
      ...(prefs?.glassStyle ? { glassStyle: prefs.glassStyle } : {}),
      ...(typeof prefs?.glassRadius === "number" ? { glassRadius: prefs.glassRadius } : {}),
      ...(prefs?.glassTint ? { glassTint: prefs.glassTint } : {}),
    })) as unknown;
    return registerResolvedTheme(res);
  } catch {
    return null;
  }
}

export function glassTintById(id?: string): GlassTintSpec {
  return GLASS_TINTS.find((t) => t.id === id) ?? GLASS_TINTS[0];
}

function resolveAccent(theme: string, accent?: string): string {
  // Monochrome green AR glasses HUD stays locked to single-wavelength phosphor green.
  if (theme === "ar-green") return "#00FF41";
  if (accent && /^#[0-9a-fA-F]{6}$/.test(accent)) return accent;
  if (theme === "apple-light") return "#007aff";
  if (theme === "midnight-ocean" || theme === "prism-glass") return "#38bdf8";
  if (theme === "emerald-noir") return "#34d399";
  if (theme === "windows-11-dark") return "#60CDFF";
  return "#0a84ff";
}

function hexWithAlpha(hex: string, aa: string): string {
  const clean = hex.startsWith("#") ? hex.slice(1) : hex;
  if (clean.length === 6) return `#${clean}${aa}`;
  return hex;
}

function bestTextOnAccent(hex: string): string {
  const clean = hex.startsWith("#") ? hex.slice(1) : hex;
  if (clean.length < 6) return "#FFFFFF";
  const r = parseInt(clean.slice(0, 2), 16) / 255;
  const g = parseInt(clean.slice(2, 4), 16) / 255;
  const b = parseInt(clean.slice(4, 6), 16) / 255;
  const lin = (c: number) => (c <= 0.03928 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4));
  const lum = 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b);
  return lum > 0.42 ? "#000000" : "#FFFFFF";
}

export function resolveTokens(prefs: Partial<ThemePrefs>): ThemeTokens {
  const theme = prefs.theme ?? DEFAULT_THEME_PREFS.theme;
  const cached = getResolvedTheme(theme);
  if (cached?.tokens) {
    const base = cached.tokens;
    const allowAccent =
      !base["--is-pixel"] && cached.meta?.allowAccentOverride !== false;
    const liveAccent =
      allowAccent && prefs.accent && /^#[0-9a-fA-F]{6}$/.test(prefs.accent)
        ? prefs.accent
        : base["--color-accent"];
    const liveAccentSoft = hexWithAlpha(liveAccent, base["--is-pixel"] ? "2B" : "28");

    if (base["--is-glass"]) {
      const gt = prefs.glassTint ? glassTintById(prefs.glassTint) : null;
      const bStyle =
        prefs.glassStyle === "blur"
          ? "blur"
          : prefs.glassStyle === "acrylic"
            ? "acrylic"
            : base["--backdrop-style"];
      const bRad =
        typeof prefs.glassRadius === "number" && prefs.glassRadius >= 4
          ? prefs.glassRadius
          : base["--backdrop-radius"];
      return {
        ...base,
        "--bg-window": gt ? gt.shellBg : base["--bg-window"],
        "--bg-active": liveAccentSoft,
        "--color-accent": liveAccent,
        "--color-accent-soft": liveAccentSoft,
        "--backdrop-style": bStyle,
        "--backdrop-radius": bRad,
        "--backdrop-tint": gt ? gt.argb : base["--backdrop-tint"],
      };
    }

    if (liveAccent !== base["--color-accent"]) {
      return {
        ...base,
        "--bg-active": liveAccentSoft,
        "--color-accent": liveAccent,
        "--color-accent-soft": liveAccentSoft,
        "--text-on-accent": bestTextOnAccent(liveAccent),
      };
    }
    return base;
  }

  const accent = resolveAccent(theme, prefs.accent);
  const accentSoft = hexWithAlpha(accent, "28");

  if (theme === "windows-11-dark") {
    return {
      ...WIN_METRICS,
      "--win-radius": 8,
      "--win-titlebar-h": 32,
      "--radius-card": 6,
      "--radius-control": 4,
      "--radius-pill": 4,
      "--is-light": false,
      "--is-glass": false,
      "--is-pixel": false,
      "--ui-style": "fluent",
      "--bg-window": "#202020",
      "--bg-titlebar": "#202020",
      "--bg-sidebar": "#202020",
      "--bg-inspector": "#202020",
      "--bg-card": "#2B2B2B",
      "--bg-surface": "#323232",
      "--bg-control": "#383838",
      "--bg-control-hover": "#424242",
      "--bg-control-active": "#4C4C4C",
      "--bg-field": "#1F1F1F",
      "--bg-zebra": "#FFFFFF06",
      "--bg-hover": "#FFFFFF0D",
      "--bg-active": accentSoft,
      "--bg-stage": "#121212",
      "--border-outer": "#FFFFFF24",
      "--border-inner": "#00000000",
      "--border-hairline": "#FFFFFF12",
      "--border-control": "#FFFFFF1C",
      "--text-primary": "#FFFFFF",
      "--text-secondary": "#D2D2D2",
      "--text-muted": "#9E9E9E",
      "--text-disabled": "#666666",
      "--text-on-accent": "#000000",
      "--color-accent": accent,
      "--color-accent-soft": accentSoft,
      "--color-success": "#6CCB5F",
      "--color-success-soft": "#6CCB5F24",
      "--color-warning": "#FCE100",
      "--color-warning-soft": "#FCE10024",
      "--color-danger": "#FF99A4",
      "--color-danger-soft": "#FF99A424",
      "--color-icon": "#F3F3F3",
      "--backdrop-style": "none",
      "--backdrop-radius": 0,
      "--backdrop-tint": "0x00000000",
    };
  }

  if (theme === "ar-green") {
    return {
      ...WIN_METRICS,
      "--is-light": false,
      "--is-glass": false,
      "--is-pixel": true,
      "--bg-window": "#020804",
      "--bg-titlebar": "#041409",
      "--bg-sidebar": "#030F07",
      "--bg-inspector": "#030D06",
      "--bg-card": "#061A0C",
      "--bg-surface": "#0A2613",
      "--bg-control": "#0E331A",
      "--bg-control-hover": "#144724",
      "--bg-control-active": "#1B5C30",
      "--bg-field": "#041108",
      "--bg-zebra": "#00FF410A",
      "--bg-hover": "#00FF4118",
      "--bg-active": "#00FF412B",
      "--bg-stage": "#010502",
      "--border-outer": "#00FF4180",
      "--border-inner": "#00FF4133",
      "--border-hairline": "#00FF4129",
      "--border-control": "#00FF4152",
      "--text-primary": "#4DFF78",
      "--text-secondary": "#1FD44E",
      "--text-muted": "#108A32",
      "--text-disabled": "#0A4F1E",
      "--text-on-accent": "#020A04",
      "--color-accent": "#00FF41",
      "--color-accent-soft": "#00FF412B",
      "--color-success": "#39FF6A",
      "--color-success-soft": "#00FF4124",
      "--color-warning": "#80FF9E",
      "--color-warning-soft": "#80FF9E22",
      "--color-danger": "#00CC36",
      "--color-danger-soft": "#00CC3624",
      "--color-icon": "#39FF6A",
      "--backdrop-style": "none",
      "--backdrop-radius": 0,
      "--backdrop-tint": "0x00000000",
    };
  }

  if (theme === "prism-glass") {
    const gt = glassTintById(prefs.glassTint);
    const bStyle = prefs.glassStyle === "blur" ? "blur" : "acrylic";
    const bRad = typeof prefs.glassRadius === "number" && prefs.glassRadius >= 4 ? prefs.glassRadius : 18;
    return {
      ...WIN_METRICS,
      "--is-light": false,
      "--is-glass": true,
      "--is-pixel": false,
      "--bg-window": gt.shellBg,
      "--bg-titlebar": "#0B101C94",
      "--bg-sidebar": "#0B101C78",
      "--bg-inspector": "#0B101C6E",
      "--bg-card": "#0B12206E",
      "--bg-surface": "#FFFFFF14",
      "--bg-control": "#FFFFFF1A",
      "--bg-control-hover": "#FFFFFF2A",
      "--bg-control-active": "#FFFFFF38",
      "--bg-field": "#090E1A8A",
      "--bg-zebra": "#FFFFFF08",
      "--bg-hover": "#FFFFFF12",
      "--bg-active": accentSoft,
      "--bg-stage": "#070B1344",
      "--border-outer": "#00000078",
      "--border-inner": "#FFFFFF34",
      "--border-hairline": "#FFFFFF20",
      "--border-control": "#FFFFFF2A",
      "--text-primary": "#F8FAFC",
      "--text-secondary": "#CBD5E1",
      "--text-muted": "#94A3B8",
      "--text-disabled": "#64748B",
      "--text-on-accent": "#FFFFFF",
      "--color-accent": accent,
      "--color-accent-soft": accentSoft,
      "--color-success": "#34D399",
      "--color-success-soft": "#34D39926",
      "--color-warning": "#FBBF24",
      "--color-warning-soft": "#FBBF2426",
      "--color-danger": "#FB7185",
      "--color-danger-soft": "#FB718526",
      "--color-icon": "#E2E8F0",
      "--backdrop-style": bStyle,
      "--backdrop-radius": bRad,
      "--backdrop-tint": gt.argb,
    };
  }

  if (theme === "apple-light") {
    return {
      ...WIN_METRICS,
      "--is-light": true,
      "--is-glass": false,
      "--is-pixel": false,
      "--bg-window": "#F2F3F7",
      "--bg-titlebar": "#E9EBF0",
      "--bg-sidebar": "#E7E9EF",
      "--bg-inspector": "#ECEEF3",
      "--bg-card": "#FFFFFF",
      "--bg-surface": "#E5E7EE",
      "--bg-control": "#DFE2EA",
      "--bg-control-hover": "#D4D8E2",
      "--bg-control-active": "#C8CDD9",
      "--bg-field": "#FFFFFF",
      "--bg-zebra": "#00000006",
      "--bg-hover": "#0000000A",
      "--bg-active": accentSoft,
      "--bg-stage": "#0D1017",
      "--border-outer": "#00000028",
      "--border-inner": "#FFFFFFA0",
      "--border-hairline": "#D6D8E0",
      "--border-control": "#C9CDD8",
      "--text-primary": "#1D1D1F",
      "--text-secondary": "#515154",
      "--text-muted": "#7C7C84",
      "--text-disabled": "#A1A1AA",
      "--text-on-accent": "#FFFFFF",
      "--color-accent": accent,
      "--color-accent-soft": accentSoft,
      "--color-success": "#248A3D",
      "--color-success-soft": "#248A3D1F",
      "--color-warning": "#C96A00",
      "--color-warning-soft": "#C96A001F",
      "--color-danger": "#D70015",
      "--color-danger-soft": "#D700151F",
      "--color-icon": "#3A3A3C",
      "--backdrop-style": "none",
      "--backdrop-radius": 0,
      "--backdrop-tint": "0x00000000",
    };
  }

  if (theme === "midnight-ocean") {
    return {
      ...WIN_METRICS,
      "--is-light": false,
      "--is-glass": false,
      "--is-pixel": false,
      "--bg-window": "#0D1526",
      "--bg-titlebar": "#14213B",
      "--bg-sidebar": "#111C33",
      "--bg-inspector": "#101A2F",
      "--bg-card": "#162440",
      "--bg-surface": "#1D2F52",
      "--bg-control": "#243963",
      "--bg-control-hover": "#2E487A",
      "--bg-control-active": "#36548D",
      "--bg-field": "#0F1A30",
      "--bg-zebra": "#FFFFFF06",
      "--bg-hover": "#FFFFFF0E",
      "--bg-active": accentSoft,
      "--bg-stage": "#080E1B",
      "--border-outer": "#020617AA",
      "--border-inner": "#38BDF824",
      "--border-hairline": "#233659",
      "--border-control": "#2F4670",
      "--text-primary": "#F0F7FF",
      "--text-secondary": "#94ACC9",
      "--text-muted": "#657D9E",
      "--text-disabled": "#475E7E",
      "--text-on-accent": "#FFFFFF",
      "--color-accent": accent,
      "--color-accent-soft": accentSoft,
      "--color-success": "#34D399",
      "--color-success-soft": "#34D39924",
      "--color-warning": "#FBBF24",
      "--color-warning-soft": "#FBBF2424",
      "--color-danger": "#FB7185",
      "--color-danger-soft": "#FB718524",
      "--color-icon": "#CBD5E1",
      "--backdrop-style": "none",
      "--backdrop-radius": 0,
      "--backdrop-tint": "0x00000000",
    };
  }

  if (theme === "emerald-noir") {
    return {
      ...WIN_METRICS,
      "--is-light": false,
      "--is-glass": false,
      "--is-pixel": false,
      "--bg-window": "#0C1714",
      "--bg-titlebar": "#132621",
      "--bg-sidebar": "#10201C",
      "--bg-inspector": "#0F1D19",
      "--bg-card": "#152924",
      "--bg-surface": "#1C362F",
      "--bg-control": "#224239",
      "--bg-control-hover": "#2B5247",
      "--bg-control-active": "#346356",
      "--bg-field": "#0E1C18",
      "--bg-zebra": "#FFFFFF06",
      "--bg-hover": "#FFFFFF0E",
      "--bg-active": accentSoft,
      "--bg-stage": "#070F0D",
      "--border-outer": "#020D0AAA",
      "--border-inner": "#34D39924",
      "--border-hairline": "#203B34",
      "--border-control": "#2C4F45",
      "--text-primary": "#ECFDF5",
      "--text-secondary": "#90B5A8",
      "--text-muted": "#608578",
      "--text-disabled": "#436459",
      "--text-on-accent": "#FFFFFF",
      "--color-accent": accent,
      "--color-accent-soft": accentSoft,
      "--color-success": "#34D399",
      "--color-success-soft": "#34D39924",
      "--color-warning": "#FBBF24",
      "--color-warning-soft": "#FBBF2424",
      "--color-danger": "#FB7185",
      "--color-danger-soft": "#FB718524",
      "--color-icon": "#D1FAE5",
      "--backdrop-style": "none",
      "--backdrop-radius": 0,
      "--backdrop-tint": "0x00000000",
    };
  }

  // Default: macos-dark
  return {
    ...WIN_METRICS,
    "--is-light": false,
    "--is-glass": false,
    "--is-pixel": false,
    "--bg-window": "#161619",
    "--bg-titlebar": "#212126",
    "--bg-sidebar": "#1D1D21",
    "--bg-inspector": "#1B1B1F",
    "--bg-card": "#232328",
    "--bg-surface": "#2C2C32",
    "--bg-control": "#34343C",
    "--bg-control-hover": "#42424C",
    "--bg-control-active": "#4E4E5A",
    "--bg-field": "#1A1A1E",
    "--bg-zebra": "#FFFFFF06",
    "--bg-hover": "#FFFFFF0D",
    "--bg-active": accentSoft,
    "--bg-stage": "#0B0C10",
    "--border-outer": "#00000099",
    "--border-inner": "#FFFFFF1E",
    "--border-hairline": "#2F2F36",
    "--border-control": "#3E3E48",
    "--text-primary": "#F5F5F7",
    "--text-secondary": "#A1A1AA",
    "--text-muted": "#71717A",
    "--text-disabled": "#52525B",
    "--text-on-accent": "#FFFFFF",
    "--color-accent": accent,
    "--color-accent-soft": accentSoft,
    "--color-success": "#30D158",
    "--color-success-soft": "#30D15824",
    "--color-warning": "#FF9F0A",
    "--color-warning-soft": "#FF9F0A24",
    "--color-danger": "#FF453A",
    "--color-danger-soft": "#FF453A24",
    "--color-icon": "#D4D4D8",
    "--backdrop-style": "none",
    "--backdrop-radius": 0,
    "--backdrop-tint": "0x00000000",
  };
}

export async function applyWindowBackdrop(tokens: ThemeTokens, override?: {
  style?: "acrylic" | "blur" | "none";
  radius?: number;
  tint?: string | number;
  cornerRadius?: number;
}) {
  const style = override?.style ?? tokens["--backdrop-style"];
  const radius = override?.radius ?? tokens["--backdrop-radius"];
  const tint = override?.tint ?? tokens["--backdrop-tint"];
  const cornerRadius = override?.cornerRadius ?? tokens["--win-radius"];
  await host
    .call("ewok.window.setBackdrop", {
      style,
      radius,
      tint,
      cornerRadius,
    })
    .catch(() => {});
}

export interface ThemeStore {
  prefs: () => ThemePrefs;
  tokens: () => ThemeTokens;
  update: (patch: Partial<ThemePrefs>) => ThemeTokens;
  reload: () => Promise<ThemeTokens>;
  syncBackdrop: () => Promise<void>;
}

export function createThemeStore(opts?: {
  syncBackdrop?: boolean;
  onChange?: (tokens: ThemeTokens, prefs: ThemePrefs) => void;
}): ThemeStore {
  const syncBd = opts?.syncBackdrop !== false;
  const prefsSig = signal<ThemePrefs>(DEFAULT_THEME_PREFS);
  const tokensSig = signal<ThemeTokens>(resolveTokens(DEFAULT_THEME_PREFS));

  const mergePrefs = (raw: Partial<ThemePrefs> | null | undefined): ThemePrefs => {
    const cur = prefsSig();
    if (!raw || typeof raw !== "object") return cur;
    return {
      theme: typeof raw.theme === "string" && raw.theme ? raw.theme : cur.theme,
      accent: typeof raw.accent === "string" && raw.accent ? raw.accent : cur.accent,
      glassStyle: raw.glassStyle === "blur" ? "blur" : raw.glassStyle === "acrylic" ? "acrylic" : cur.glassStyle,
      glassRadius: typeof raw.glassRadius === "number" && raw.glassRadius >= 4 ? raw.glassRadius : cur.glassRadius,
      glassTint:
        raw.glassTint && GLASS_TINTS.some((g) => g.id === raw.glassTint)
          ? raw.glassTint
          : cur.glassTint,
    };
  };

  const commit = (next: ThemePrefs): ThemeTokens => {
    const wasGlass = tokensSig()["--is-glass"];
    const tok = resolveTokens(next);
    const willBeGlass = tok["--is-glass"];

    if (syncBd && willBeGlass && !wasGlass) {
      // Turn on compositor blur before painting translucent glass surface so
      // the window never briefly flashes see-through.
      prefsSig.set(next);
      void applyWindowBackdrop(tok).then(() => {
        tokensSig.set(tok);
        opts?.onChange?.(tok, next);
      });
      return tok;
    }

    prefsSig.set(next);
    tokensSig.set(tok);
    if (syncBd) {
      if (wasGlass && !willBeGlass) {
        // Paint opaque surface first, then clear backdrop on the next tick.
        setTimeout(() => {
          void applyWindowBackdrop(tok);
        }, 20);
      } else {
        void applyWindowBackdrop(tok);
      }
    }
    opts?.onChange?.(tok, next);
    return tok;
  };

  const reload = async (): Promise<ThemeTokens> => {
    const readText = async (path: string): Promise<string | null> => {
      try {
        const res = (await host.call("ewok.fs.read", { path })) as {
          ok?: boolean;
          text?: string;
        };
        return res?.ok && typeof res.text === "string" ? res.text : null;
      } catch {
        return null;
      }
    };

    const [etcThemeText, savedText, liveText, liveThemeText] = await Promise.all([
      readText("/etc/desk/theme.json"),
      readText("/etc/desk/settings.json"),
      readText("/tmp/desk-settings.json"),
      readText("/tmp/desk-theme.txt"),
    ]);

    let etcTheme: string | undefined;
    if (etcThemeText) {
      try {
        const parsed = JSON.parse(etcThemeText) as { theme?: string };
        if (typeof parsed.theme === "string" && parsed.theme) etcTheme = parsed.theme;
      } catch {}
    }

    let saved: Partial<ThemePrefs> | null = null;
    if (savedText) {
      try {
        saved = JSON.parse(savedText) as Partial<ThemePrefs>;
      } catch {}
    }

    let live: Partial<ThemePrefs> | null = null;
    if (liveText) {
      try {
        live = JSON.parse(liveText) as Partial<ThemePrefs>;
      } catch {}
    }

    const liveTheme = liveThemeText?.trim() || undefined;

    // Priority (lowest -> highest): boot theme.json < saved settings.json
    // < live RAM /tmp/desk-settings.json < live RAM /tmp/desk-theme.txt
    const merged = mergePrefs({
      ...(etcTheme ? { theme: etcTheme } : {}),
      ...(saved ?? {}),
      ...(live ?? {}),
      ...(liveTheme ? { theme: liveTheme } : {}),
    });
    await fetchResolvedTheme(merged.theme, merged);
    return commit(merged);
  };

  let receivedLive = false;
  host.on("ewok.settings.changed", (ev: unknown) => {
    const raw = ev as (Partial<ThemePrefs> & { resolvedTheme?: unknown }) | null;
    if (!raw || typeof raw !== "object") return;
    receivedLive = true;
    if (raw.resolvedTheme) {
      registerResolvedTheme(raw.resolvedTheme);
    }
    const next = mergePrefs(raw);
    commit(next);
    if (!raw.resolvedTheme && !getResolvedTheme(next.theme)) {
      void fetchResolvedTheme(next.theme, next).then((res) => {
        if (res) commit(prefsSig());
      });
    }
  });

  setTimeout(() => {
    if (!receivedLive) {
      void reload();
    } else if (syncBd) {
      void applyWindowBackdrop(tokensSig());
    }
  }, 20);

  return {
    prefs: () => prefsSig(),
    tokens: () => tokensSig(),
    update: (patch: Partial<ThemePrefs>) => commit(mergePrefs(patch)),
    reload,
    syncBackdrop: () => applyWindowBackdrop(tokensSig()),
  };
}
