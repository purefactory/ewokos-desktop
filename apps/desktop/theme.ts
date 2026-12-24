// The shell's geometry & live theme tokens (backed by unified ./shared/theme).

import { getResolvedTheme, glassTintById, resolveTokens } from "./shared/theme";
import { wallpaperById } from "./shared/wallpapers";
import type { ShellPrefs } from "./system";

export const theme = {
  font: {
    /** Average advance of the UI font (Sarasa Mono SC: half its size), for
     * sizing windows that do not follow their content. */
    charWidth: 0.55,
  },
  menuBar: {
    height: 28,
    padX: 12,
    gap: 2,
    fontSize: 13,
    background: "#14161ACC",
    border: "#FFFFFF1A",
    text: "#FFFFFF",
    titlePadX: 9,
    titleRadius: 5,
    titleOpen: "#FFFFFF33",
    glyph: 15,
  },
  menu: {
    minWidth: 200,
    padding: 5,
    radius: 8,
    background: "#252528F5",
    border: "#FFFFFF2E",
    separator: "#FFFFFF24",
    separatorHeight: 9,
    itemHeight: 26,
    itemPadX: 10,
    itemRadius: 5,
    checkWidth: 18,
    fontSize: 13,
    charWidth: 13 * 0.56,
    text: "#FFFFFF",
    shortcut: "#FFFFFF8C",
    disabled: "#FFFFFF52",
  },
  dock: {
    icon: 48,
    gap: 8,
    padX: 12,
    padY: 11,
    /** Vertical offset for the absolute-positioned running dot under icons. */
    dotRow: 0,
    dot: 4,
    radius: 18,
    marginBottom: 16,
    /** Gap between Dock top edge and hover tooltip window. */
    tooltipGap: 6,
    background: "rgba(255,255,255,0.14)",
    border: "rgba(255,255,255,0.22)",
    separator: "rgba(255,255,255,0.26)",
    dotColor: "#FFFFFFD9",
  },
  desktop: {
    title: 44,
    subtitle: 15,
    text: "#FFFFFF",
    subtle: "#FFFFFFB3",
  },
} as const;

function withAlpha(hex: string, aa: string): string {
  const clean = hex.startsWith("#") ? hex.slice(1) : hex;
  return clean.length === 6 ? `#${clean}${aa}` : hex;
}

export function themeDisplayName(id: string): string {
  const cachedLabel = getResolvedTheme(id)?.meta?.label;
  if (cachedLabel) return cachedLabel;
  switch (id) {
    case "macos-dark":
      return "EwokOS Dark";
    case "apple-light":
      return "Apple Light";
    case "midnight-ocean":
      return "Midnight Ocean";
    case "emerald-noir":
      return "Emerald Noir";
    case "prism-glass":
      return "Prism Glass";
    case "ar-green":
      return "AR Pixel HUD";
    case "windows-11-dark":
      return "Windows 11";
    default:
      return id || "EwokOS Dark";
  }
}

export interface MenuBarPalette {
  visible: boolean;
  isLight: boolean;
  isGlass: boolean;
  isPixel: boolean;
  bg: string;
  border: string;
  text: string;
  titleOpen: string;
  titleHover: string;
  backdropStyle: "acrylic" | "blur" | "none";
  backdropRadius: number;
  backdropTint: string;
}

export function resolveEffectiveWallpaper(p: ShellPrefs): string {
  if (p.wallpaperPreset && p.wallpaperPreset.length > 0) return p.wallpaperPreset;
  const shellWp = getResolvedTheme(p.theme)?.shell?.wallpaper;
  if (shellWp && shellWp.length > 0) return shellWp;
  if (p.theme === "windows-11-dark") return "win11-bloom";
  return "starwars";
}

export function shouldShowDesktopTitle(p: ShellPrefs): boolean {
  return Boolean(p.showDesktopTitle);
}

export function resolveMenuBarTheme(p: ShellPrefs): MenuBarPalette {
  const tok = resolveTokens(p);
  const resolved = getResolvedTheme(p.theme);
  const mbStyle = resolved?.shell?.menuBarStyle;
  const visible = mbStyle === "none" ? false : p.theme === "windows-11-dark" ? false : true;
  if (tok["--is-pixel"]) {
    return {
      visible,
      isLight: false,
      isGlass: false,
      isPixel: true,
      bg: "#020A04CC",
      border: "#00000000",
      text: "#4DFF78",
      titleOpen: "#00FF4130",
      titleHover: "#00FF411A",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  const accent = tok["--color-accent"];
  const isLightWallpaper = wallpaperById(resolveEffectiveWallpaper(p))?.isLight === true;
  const forceDarkInk = p.menuBarStyle === "light";
  const forceLightInk = p.menuBarStyle === "dark";
  // With a fully transparent, borderless menu bar, ink contrast must follow the
  // wallpaper behind y=0..40 so text/icons stay crisp under every theme (even
  // Apple Light over the dark Star Wars starry sky).
  const isLight = forceDarkInk || (!forceLightInk && isLightWallpaper);

  if (isLight) {
    return {
      visible,
      isLight: true,
      isGlass: false,
      isPixel: false,
      bg: "transparent",
      border: "transparent",
      text: "#1D1D1F",
      titleOpen: withAlpha(accent, "2E"),
      titleHover: "#00000014",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  return {
    visible,
    isLight: false,
    isGlass: false,
    isPixel: false,
    bg: "transparent",
    border: "transparent",
    text: "#F8FAFC",
    titleOpen: withAlpha(accent, "44"),
    titleHover: "#FFFFFF20",
    backdropStyle: "none",
    backdropRadius: 0,
    backdropTint: "0x00000000",
  };
}

export interface DockPalette {
  isLight: boolean;
  isGlass: boolean;
  isPixel: boolean;
  isFluent: boolean;
  dockLayout: "floating-pill" | "full-taskbar";
  dockIndicator: "dot" | "pill-bar";
  taskbarStart: boolean;
  taskbarTray: boolean;
  dockRadius: number;
  dockMarginBottom: number;
  bg: string;
  border: string;
  separator: string;
  dotColor: string;
  dockDotActive: string;
  iconHover: string;
  tooltipBg: string;
  tooltipBorder: string;
  tooltipText: string;
  miniBg: string;
  miniBgHover: string;
  miniTitleBg: string;
  miniBorder: string;
  miniBorderHover: string;
  miniDivider: string;
  miniLine1: string;
  miniLine2: string;
  backdropStyle: "acrylic" | "blur" | "none";
  backdropRadius: number;
  backdropTint: string;
}

const LEGACY_BUILTIN_IDS = new Set([
  "macos-dark",
  "apple-light",
  "midnight-ocean",
  "emerald-noir",
  "prism-glass",
  "ar-green",
]);

export function resolveDockTheme(p: ShellPrefs): DockPalette {
  const tok = resolveTokens(p);
  const resolved = getResolvedTheme(p.theme);
  const shell = resolved?.shell;
  const dockLayout: "floating-pill" | "full-taskbar" =
    shell?.dockStyle === "full-taskbar" || p.theme === "windows-11-dark"
      ? "full-taskbar"
      : "floating-pill";
  const dockIndicator: "dot" | "pill-bar" =
    shell?.dockIndicator === "pill-bar" || p.theme === "windows-11-dark"
      ? "pill-bar"
      : "dot";
  const isFluent = tok["--ui-style"] === "fluent" || p.theme === "windows-11-dark";
  const taskbarStart =
    shell?.taskbarStart === true || (dockLayout === "full-taskbar" && p.theme === "windows-11-dark");
  const taskbarTray =
    shell?.taskbarTray === true || (dockLayout === "full-taskbar" && p.theme === "windows-11-dark");
  const dockRadius =
    dockLayout === "full-taskbar"
      ? 0
      : typeof shell?.dockRadius === "number" && shell.dockRadius >= 0
        ? shell.dockRadius
        : theme.dock.radius;
  const dockMarginBottom = dockLayout === "full-taskbar" ? 0 : theme.dock.marginBottom;
  const baseGeo = { isFluent, dockLayout, dockIndicator, taskbarStart, taskbarTray, dockRadius, dockMarginBottom };

  if (tok["--is-pixel"]) {
    return {
      ...baseGeo,
      isLight: false,
      isGlass: false,
      isPixel: true,
      bg: "#031208D9",
      border: "#00FF4155",
      separator: "#00FF4138",
      dotColor: "#00FF41",
      dockDotActive: "#00FF41",
      iconHover: "#00FF4122",
      tooltipBg: "#041409F2",
      tooltipBorder: "#00FF4166",
      tooltipText: "#4DFF78",
      miniBg: "#041409E8",
      miniBgHover: "#082612F5",
      miniTitleBg: "#061D0D",
      miniBorder: "#00FF4148",
      miniBorderHover: "#00FF4199",
      miniDivider: "#00FF4133",
      miniLine1: "#00FF414D",
      miniLine2: "#00FF4126",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  const forceLight = p.dockStyle === "light";
  const forceDark = p.dockStyle === "dark";
  const isLight = forceLight || (!forceDark && tok["--is-light"]);
  const isGlass = !forceLight && !forceDark && tok["--is-glass"];

  // Custom & v2 declarative themes (e.g. windows-11-dark or user themes)
  if (!forceLight && !forceDark && !LEGACY_BUILTIN_IDS.has(p.theme)) {
    const accent = tok["--color-accent"];
    const bg =
      shell?.dockBg ||
      (dockLayout === "full-taskbar"
        ? withAlpha(tok["--bg-titlebar"], "F2")
        : withAlpha(tok["--bg-card"], "D8"));
    const border = shell?.dockBorder || tok["--border-hairline"];
    const dotColor = shell?.dockDot || (isLight ? "#1D1D1F99" : "#FFFFFF9E");
    const dockDotActive = shell?.dockDotActive || accent;
    return {
      ...baseGeo,
      isLight,
      isGlass,
      isPixel: false,
      bg,
      border,
      separator: tok["--border-hairline"],
      dotColor,
      dockDotActive,
      iconHover: tok["--bg-hover"],
      tooltipBg: withAlpha(tok["--bg-card"], "F5"),
      tooltipBorder: tok["--border-control"],
      tooltipText: tok["--text-primary"],
      miniBg: withAlpha(tok["--bg-card"], "EE"),
      miniBgHover: withAlpha(tok["--bg-surface"], "F8"),
      miniTitleBg: tok["--bg-titlebar"],
      miniBorder: tok["--border-control"],
      miniBorderHover: withAlpha(accent, "99"),
      miniDivider: tok["--border-hairline"],
      miniLine1: isLight ? "#0000002E" : "#FFFFFF2E",
      miniLine2: isLight ? "#0000001A" : "#FFFFFF1A",
      backdropStyle: tok["--backdrop-style"],
      backdropRadius: tok["--backdrop-radius"],
      backdropTint: tok["--backdrop-tint"],
    };
  }

  if (isLight) {
    return {
      ...baseGeo,
      isLight: true,
      isGlass: false,
      isPixel: false,
      bg: "rgba(255,255,255,0.38)",
      border: "rgba(255,255,255,0.55)",
      separator: "#00000024",
      dotColor: "#1D1D1FCC",
      dockDotActive: tok["--color-accent"],
      iconHover: "#00000012",
      tooltipBg: "#FFFFFFF2",
      tooltipBorder: "#00000020",
      tooltipText: "#1D1D1F",
      miniBg: "#F4F6FAEE",
      miniBgHover: "#FFFFFFFA",
      miniTitleBg: "#E6E9F0",
      miniBorder: "#00000026",
      miniBorderHover: "#00000048",
      miniDivider: "#00000016",
      miniLine1: "#0000002E",
      miniLine2: "#0000001A",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  if (isGlass) {
    return {
      ...baseGeo,
      isLight: false,
      isGlass: true,
      isPixel: false,
      bg: "rgba(255,255,255,0.14)",
      border: "rgba(255,255,255,0.26)",
      separator: "#FFFFFF38",
      dotColor: "#F8FAFC",
      dockDotActive: tok["--color-accent"],
      iconHover: "#FFFFFF24",
      tooltipBg: "#0D1322DE",
      tooltipBorder: "#FFFFFF34",
      tooltipText: "#F8FAFC",
      miniBg: "#121A2CCC",
      miniBgHover: "#1B2640E8",
      miniTitleBg: "#1C263CD8",
      miniBorder: "#FFFFFF38",
      miniBorderHover: "#FFFFFF72",
      miniDivider: "#FFFFFF20",
      miniLine1: "#FFFFFF34",
      miniLine2: "#FFFFFF1E",
      backdropStyle: tok["--backdrop-style"],
      backdropRadius: tok["--backdrop-radius"],
      backdropTint: tok["--backdrop-tint"],
    };
  }
  if (!forceDark && p.theme === "midnight-ocean") {
    return {
      ...baseGeo,
      isLight: false,
      isGlass: false,
      isPixel: false,
      bg: "rgba(56,189,248,0.14)",
      border: "rgba(56,189,248,0.28)",
      separator: "#38BDF836",
      dotColor: "#E0F2FE",
      dockDotActive: "#38BDF8",
      iconHover: "#FFFFFF1E",
      tooltipBg: "#111F38F2",
      tooltipBorder: "#38BDF834",
      tooltipText: "#F0F7FF",
      miniBg: "#13223EEB",
      miniBgHover: "#1C3054F5",
      miniTitleBg: "#1A2C4C",
      miniBorder: "#38BDF838",
      miniBorderHover: "#38BDF878",
      miniDivider: "#FFFFFF18",
      miniLine1: "#FFFFFF2E",
      miniLine2: "#FFFFFF1A",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  if (!forceDark && p.theme === "emerald-noir") {
    return {
      ...baseGeo,
      isLight: false,
      isGlass: false,
      isPixel: false,
      bg: "rgba(52,211,153,0.14)",
      border: "rgba(52,211,153,0.28)",
      separator: "#34D39936",
      dotColor: "#D1FAE5",
      dockDotActive: "#34D399",
      iconHover: "#FFFFFF1E",
      tooltipBg: "#0F231DF2",
      tooltipBorder: "#34D39934",
      tooltipText: "#ECFDF5",
      miniBg: "#122620EB",
      miniBgHover: "#19352CF5",
      miniTitleBg: "#19332B",
      miniBorder: "#34D39938",
      miniBorderHover: "#34D39978",
      miniDivider: "#FFFFFF18",
      miniLine1: "#FFFFFF2E",
      miniLine2: "#FFFFFF1A",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  return {
    ...baseGeo,
    isLight: false,
    isGlass: false,
    isPixel: false,
    bg: "rgba(255,255,255,0.14)",
    border: "rgba(255,255,255,0.22)",
    separator: "rgba(255,255,255,0.26)",
    dotColor: "#FFFFFFD9",
    dockDotActive: tok["--color-accent"],
    iconHover: "#FFFFFF1C",
    tooltipBg: "#181A20EB",
    tooltipBorder: "#FFFFFF2A",
    tooltipText: "#FFFFFF",
    miniBg: "#1E222CEB",
    miniBgHover: "#2A2F3BF5",
    miniTitleBg: "#2C313E",
    miniBorder: "#FFFFFF33",
    miniBorderHover: "#FFFFFF66",
    miniDivider: "#FFFFFF18",
    miniLine1: "#FFFFFF2A",
    miniLine2: "#FFFFFF18",
    backdropStyle: "none",
    backdropRadius: 0,
    backdropTint: "0x00000000",
  };
}

export interface MenuPalette {
  isLight: boolean;
  isGlass: boolean;
  isPixel: boolean;
  bg: string;
  border: string;
  separator: string;
  text: string;
  shortcut: string;
  disabled: string;
  hoverBg: string;
  hoverText: string;
  hoverShortcut: string;
  backdropStyle: "acrylic" | "blur" | "none";
  backdropRadius: number;
  backdropTint: string;
}

export function resolveMenuTheme(p: ShellPrefs): MenuPalette {
  const tok = resolveTokens(p);
  if (tok["--is-pixel"]) {
    return {
      isLight: false,
      isGlass: false,
      isPixel: true,
      bg: "#041409F5",
      border: "#00FF4166",
      separator: "#00FF4133",
      text: "#4DFF78",
      shortcut: "#1FD44E",
      disabled: "#0D6625",
      hoverBg: "#00FF41",
      hoverText: "#020A04",
      hoverShortcut: "#020A04CC",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  const accent = tok["--color-accent"];
  if (!LEGACY_BUILTIN_IDS.has(p.theme)) {
    return {
      isLight: tok["--is-light"],
      isGlass: tok["--is-glass"],
      isPixel: false,
      bg: withAlpha(tok["--bg-card"], "F5"),
      border: tok["--border-control"],
      separator: tok["--border-hairline"],
      text: tok["--text-primary"],
      shortcut: tok["--text-secondary"],
      disabled: tok["--text-disabled"],
      hoverBg: accent,
      hoverText: tok["--text-on-accent"],
      hoverShortcut: withAlpha(tok["--text-on-accent"], "CC"),
      backdropStyle: tok["--backdrop-style"],
      backdropRadius: tok["--backdrop-radius"],
      backdropTint: tok["--backdrop-tint"],
    };
  }
  if (tok["--is-light"]) {
    return {
      isLight: true,
      isGlass: false,
      isPixel: false,
      bg: "#F8F9FBF5",
      border: "#00000024",
      separator: "#00000018",
      text: "#1D1D1F",
      shortcut: "#6E6E73",
      disabled: "#A1A1AA",
      hoverBg: accent,
      hoverText: "#FFFFFF",
      hoverShortcut: "#FFFFFFCC",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  if (tok["--is-glass"]) {
    const gt = glassTintById(p.glassTint);
    return {
      isLight: false,
      isGlass: true,
      isPixel: false,
      bg: gt.shellBg,
      border: "#FFFFFF34",
      separator: "#FFFFFF24",
      text: "#F8FAFC",
      shortcut: "#CBD5E1B8",
      disabled: "#94A3B870",
      hoverBg: accent,
      hoverText: "#FFFFFF",
      hoverShortcut: "#FFFFFFCC",
      backdropStyle: tok["--backdrop-style"],
      backdropRadius: tok["--backdrop-radius"],
      backdropTint: tok["--backdrop-tint"],
    };
  }
  if (p.theme === "midnight-ocean") {
    return {
      isLight: false,
      isGlass: false,
      isPixel: false,
      bg: "#13213BF5",
      border: "#38BDF834",
      separator: "#38BDF824",
      text: "#F0F7FF",
      shortcut: "#94ACC9",
      disabled: "#5A7294",
      hoverBg: accent,
      hoverText: "#FFFFFF",
      hoverShortcut: "#FFFFFFCC",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  if (p.theme === "emerald-noir") {
    return {
      isLight: false,
      isGlass: false,
      isPixel: false,
      bg: "#122520F5",
      border: "#34D39934",
      separator: "#34D39924",
      text: "#ECFDF5",
      shortcut: "#90B5A8",
      disabled: "#517568",
      hoverBg: accent,
      hoverText: "#FFFFFF",
      hoverShortcut: "#FFFFFFCC",
      backdropStyle: "none",
      backdropRadius: 0,
      backdropTint: "0x00000000",
    };
  }
  return {
    isLight: false,
    isGlass: false,
    isPixel: false,
    bg: "#25252AF5",
    border: "#FFFFFF2C",
    separator: "#FFFFFF22",
    text: "#F5F5F7",
    shortcut: "#FFFFFF8C",
    disabled: "#FFFFFF52",
    hoverBg: accent,
    hoverText: "#FFFFFF",
    hoverShortcut: "#FFFFFFCC",
    backdropStyle: "none",
    backdropRadius: 0,
    backdropTint: "0x00000000",
  };
}
