// Shared responsive viewport & size-class helper for EwokOS NSH apps.
// Adapts automatically across PC Desktop, iPad (Portrait/Landscape), and iPhone Air.
//
// Breakpoints (logical points, matching Apple HIG size classes):
//   - compact:  width < 640   (iPhone Air 420x912, narrow split/phone)
//   - medium:   640..959      (iPad Portrait, compact PC window, phone landscape)
//   - regular:  width >= 960  (iPad Landscape 1376x1032, PC Desktop)

import { host, signal } from "nsh";

export type SizeClass = "compact" | "medium" | "regular";

export interface ViewportSize {
  width: number;
  height: number;
}

export interface ResponsiveOptions {
  defaultWidth?: number;
  defaultHeight?: number;
  onChange?: (w: number, h: number) => void;
}

export interface ResponsiveState {
  size: () => ViewportSize;
  width: () => number;
  height: () => number;
  scale: () => number;
  sizeClass: () => SizeClass;
  isCompact: () => boolean;
  isMedium: () => boolean;
  isWide: () => boolean;
  isPortrait: () => boolean;
  onLayout: (e: { bounds?: { size?: { width?: number; height?: number } } }) => void;
}

export function classifyWidth(w: number): SizeClass {
  if (w < 640) return "compact";
  if (w < 960) return "medium";
  return "regular";
}

export function createResponsive(opts?: ResponsiveOptions): ResponsiveState {
  const initW = opts?.defaultWidth ?? 820;
  const initH = opts?.defaultHeight ?? 520;
  const sizeSig = signal<ViewportSize>({ width: initW, height: initH });
  const scaleSig = signal(1);
  let hasExactWindowSize = false;

  const update = (rawW: number, rawH: number, exact: boolean) => {
    const w = Math.round(rawW);
    const h = Math.round(rawH);
    if (!Number.isFinite(w) || !Number.isFinite(h) || w < 80 || h < 80) return;
    if (exact) hasExactWindowSize = true;
    const prev = sizeSig();
    if (prev.width === w && prev.height === h) return;
    sizeSig.set({ width: w, height: h });
    opts?.onChange?.(w, h);
  };

  host.on("ewok.window.resized", (ev: unknown) => {
    const d = ev as { width?: number; height?: number; scale?: number } | null;
    if (!d) return;
    if (typeof d.scale === "number" && d.scale > 0) scaleSig.set(d.scale);
    if (typeof d.width === "number" && typeof d.height === "number") {
      update(d.width, d.height, true);
    }
  });

  host.on("ewok.connected", (ev: unknown) => {
    const raw = ev as {
      width?: number;
      height?: number;
      scale?: number;
      display?: { width?: number; height?: number; scale?: number };
    } | null;
    if (!raw) return;
    const d = raw.display ?? raw;
    if (typeof d.scale === "number" && d.scale > 0) scaleSig.set(d.scale);
    if (!hasExactWindowSize && typeof d.width === "number" && typeof d.height === "number") {
      // Seed compact phone dimensions immediately if display itself is narrower than default.
      if (d.width < initW || d.height < initH) {
        update(Math.min(initW, d.width), Math.min(initH, d.height), false);
      }
    }
  });

  const onLayout = (e: { bounds?: { size?: { width?: number; height?: number } } }) => {
    const w = e?.bounds?.size?.width;
    const h = e?.bounds?.size?.height;
    if (typeof w === "number" && typeof h === "number") {
      update(w, h, true);
    }
  };

  const width = () => sizeSig().width;
  const height = () => sizeSig().height;
  const sizeClass = () => classifyWidth(width());

  return {
    size: () => sizeSig(),
    width,
    height,
    scale: () => scaleSig(),
    sizeClass,
    isCompact: () => width() < 640,
    isMedium: () => width() >= 640 && width() < 960,
    isWide: () => width() >= 960,
    isPortrait: () => height() > width(),
    onLayout,
  };
}
