// The Dock: a transparent panel centered at the bottom of the display, a
// frosted pill of app icons in it. A dot marks a running app; a press
// brings its newest window forward (restoring it when minimized), or
// launches it. Minimized windows appear as miniature window tiles between
// the separator and Trash; pressing a tile restores that exact window.

import { cleanup, effect, Image, Scroll, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { type DockItem, matches } from "./config";
import { appIcon } from "./icons";
import { isShellAppId } from "./MenuBar";
import { AppIconTile } from "./shared/AppIcon";
import { imeState, initImeClient, selectImeSource } from "./shared/ime";
import {
  type AppEntry,
  desktopApps,
  display,
  type Rect,
  prefs,
  setWindowBackdrop,
  setWindowTransform,
  type WinInfo,
  windows,
  wm,
} from "./system";
import { resolveDockTheme, theme } from "./theme";

const TASKBAR_H = 48;

const svgData = (svg: string) => `data:image/svg+xml,${encodeURIComponent(svg)}`;

// Authentic Windows 11 4-pane Fluent blue Start logo
const WIN11_START_LOGO = svgData(
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">` +
    `<rect x="2" y="2" width="9.3" height="9.3" rx="1.4" fill="#75D5FF"/>` +
    `<rect x="12.7" y="2" width="9.3" height="9.3" rx="1.4" fill="#3CB4FF"/>` +
    `<rect x="2" y="12.7" width="9.3" height="9.3" rx="1.4" fill="#2196F3"/>` +
    `<rect x="12.7" y="12.7" width="9.3" height="9.3" rx="1.4" fill="#0078D4"/>` +
    `</svg>`,
);

const trayIcon = (inner: string, color: string) =>
  svgData(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="${color}" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">${inner}</svg>`,
  );

const iconSearch = (c: string) =>
  trayIcon(`<circle cx="11" cy="11" r="6.8"/><path d="m19.5 19.5-3.4-3.4"/>`, c);

const iconWifi = (c: string) =>
  trayIcon(
    `<path d="M3 8.8a13.5 13.5 0 0 1 18 0"/><path d="M6.4 12.4a8.6 8.6 0 0 1 11.2 0"/><path d="M9.8 15.8a3.9 3.9 0 0 1 4.4 0"/><circle cx="12" cy="19.2" r="1.2" fill="${c}" stroke="none"/>`,
    c,
  );

const iconSpeaker = (c: string) =>
  trayIcon(
    `<path d="M11 6 6.5 9.5H3.5v5h3L11 18z" fill="${c}" stroke="none"/><path d="M15 9a4.5 4.5 0 0 1 0 6"/><path d="M18 6.5a8 8 0 0 1 0 11"/>`,
    c,
  );

const iconBattery = (c: string) =>
  trayIcon(
    `<rect x="2.5" y="7" width="16.5" height="10" rx="2"/><rect x="5" y="9.5" width="10.5" height="5" rx="0.8" fill="${c}" stroke="none"/><path d="M21.2 10.2v3.6"/>`,
    c,
  );

const iconWeather = svgData(
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">` +
    `<circle cx="15.5" cy="9" r="4.5" fill="#FDB813"/>` +
    `<path d="M6.5 19h10.5a4 4 0 0 0 .6-7.95A5.5 5.5 0 0 0 7 9.6 4.2 4.2 0 0 0 6.5 19z" fill="#60CDFF"/>` +
    `</svg>`,
);

const pad2 = (n: number) => String(n).padStart(2, "0");
function taskbarClockNow() {
  const now = new Date();
  return {
    time: `${pad2(now.getHours())}:${pad2(now.getMinutes())}`,
    date: `${now.getFullYear()}/${now.getMonth() + 1}/${now.getDate()}`,
  };
}

const d = theme.dock;
/** How long an icon pulses after a launch with no window yet. */
const LAUNCH_MS = 8000;
const TOOLTIP_H = 22;
const HOTSPOT_H = 8;

function measureTooltipWidth(label: string): number {
  let w = 0;
  for (let i = 0; i < label.length; i++) {
    w += label.charCodeAt(i) > 0x7f ? 12.2 : 6.2;
  }
  return Math.max(44, Math.ceil(w) + 16);
}
const AUTO_HIDE_DELAY_MS = 450;
const SLIDE_ANIM_MS = 200;
const MIN_ICON = 38;
const MIN_GAP = 6;
const MIN_PAD_X = 8;
const OVERFLOW_PAD_X = 4;
const SCROLL_TRACK_PAD = 2;
const CHEVRON_W = 20;
const DOT_SLOT_PAD = 7;

export interface DockMetrics {
  width: number;
  height: number;
  icon: number;
  gap: number;
  padX: number;
  overflow: boolean;
  contentWidth: number;
  viewportWidth: number;
}

function dockTrackWidth(leftCount: number, rightCount: number, icon: number, gap: number): number {
  const n = leftCount + rightCount;
  const hasSep = leftCount > 0 && rightCount > 0;
  return n * icon + Math.max(0, n - 1) * gap + (hasSep ? gap + 1 : 0);
}

/**
 * Computes macOS-style adaptive Dock geometry:
 * 1. Full-size icons when all items fit inside `maxWidth`.
 * 2. Smooth icon & gap scaling down to `MIN_ICON` (38 pt) as apps grow.
 * 3. Horizontal `<Scroll>` with edge chevrons when even `MIN_ICON` exceeds `maxWidth`.
 */
export function computeDockMetrics(
  leftCount: number,
  rightCount: number,
  maxWidth?: number,
): DockMetrics {
  const n = leftCount + rightCount;
  const hasSep = leftCount > 0 && rightCount > 0;
  const baseTrack = dockTrackWidth(leftCount, rightCount, d.icon, d.gap);
  const naturalW = d.padX * 2 + baseTrack + 2;

  if (maxWidth === undefined || maxWidth <= 0 || naturalW <= maxWidth) {
    return {
      width: Math.max(d.padX * 2 + d.icon + 2, naturalW),
      height: d.padY * 2 + d.icon + d.dotRow,
      icon: d.icon,
      gap: d.gap,
      padX: d.padX,
      overflow: false,
      contentWidth: baseTrack,
      viewportWidth: baseTrack,
    };
  }

  const minTrack = dockTrackWidth(leftCount, rightCount, MIN_ICON, MIN_GAP);
  const minTotal = MIN_PAD_X * 2 + minTrack + 2;

  if (minTotal <= maxWidth && n > 0) {
    const t = Math.max(0, Math.min(1, (maxWidth - minTotal) / Math.max(1, naturalW - minTotal)));
    const padX = Math.round(MIN_PAD_X + (d.padX - MIN_PAD_X) * t);
    const gap = Math.round(MIN_GAP + (d.gap - MIN_GAP) * t);
    const sepW = hasSep ? gap + 1 : 0;
    const availIcons = maxWidth - 2 - padX * 2 - Math.max(0, n - 1) * gap - sepW;
    const icon = Math.max(MIN_ICON, Math.min(d.icon, Math.floor(availIcons / n)));
    const track = dockTrackWidth(leftCount, rightCount, icon, gap);
    const width = Math.min(maxWidth, padX * 2 + track + 2);
    return {
      width,
      height: d.padY * 2 + icon + d.dotRow,
      icon,
      gap,
      padX,
      overflow: false,
      contentWidth: track,
      viewportWidth: track,
    };
  }

  const icon = MIN_ICON;
  const gap = MIN_GAP;
  const padX = OVERFLOW_PAD_X;
  const contentWidth = dockTrackWidth(leftCount, rightCount, icon, gap) + SCROLL_TRACK_PAD * 2;
  const viewportWidth = Math.max(icon, maxWidth - 2 - padX * 2 - CHEVRON_W * 2);
  return {
    width: maxWidth,
    height: d.padY * 2 + icon + d.dotRow,
    icon,
    gap,
    padX,
    overflow: contentWidth > viewportWidth + 1,
    contentWidth,
    viewportWidth,
  };
}

export function dockSize(
  leftCount: number,
  rightCount: number,
  maxWidth?: number,
): { width: number; height: number } {
  const m = computeDockMetrics(leftCount, rightCount, maxWidth);
  return { width: m.width, height: m.height };
}

/** The newest window of `item`, preferring one that is not minimized. */
export function windowOf(item: DockItem, list: WinInfo[]): WinInfo | null {
  let found: WinInfo | null = null;
  for (const w of list) {
    if (!matches(item, w)) continue;
    if (found === null || found.state === "minimized" || w.state !== "minimized") found = w;
  }
  return found;
}

function appEntryForWindow(w: WinInfo): AppEntry | undefined {
  const appLow = (w.app || "").toLowerCase();
  const titleLow = (w.title || "").toLowerCase();
  return desktopApps().find(
    (a) =>
      a.id.toLowerCase() === appLow ||
      a.shortId.toLowerCase() === appLow ||
      a.icon.toLowerCase() === appLow ||
      a.name.toLowerCase() === titleLow ||
      a.shortId.toLowerCase() === titleLow,
  );
}

function windowIconProps(w: WinInfo, items: DockItem[]) {
  const pinned = items.find((i) => matches(i, w));
  if (pinned) return { icon: pinned.icon, name: pinned.label };
  const reg = appEntryForWindow(w);
  if (reg) {
    return {
      icon: reg.icon,
      name: reg.name,
      iconFile: reg.iconFile,
      accent: reg.accent,
    };
  }
  return { icon: w.app, name: w.title || w.app };
}

interface HoverTarget {
  key: string;
  label: string;
}

export function Dock(props: {
  area: Rect;
  items: DockItem[];
  onLaunch: (item: DockItem) => Promise<unknown>;
  startMenuOpen?: () => boolean;
  onToggleStartMenu?: () => void;
  onStartAnchorX?: (x: number) => void;
  controlCenterOpen?: () => boolean;
  onToggleControlCenter?: () => void;
  onAbout?: () => void;
}) {
  initImeClient();
  const apps = props.items.filter((i) => i.section === "apps");
  const end = props.items.filter((i) => i.section === "end");
  const initialSize = dockSize(apps.length, end.length, props.area.width - 16);

  const launching = signal<Record<string, number>>({});
  const hovered = signal<HoverTarget | null>(null);
  const scrollX = signal(0);
  const tbClock = signal(taskbarClockNow());
  const tbClockTimer = setInterval(() => {
    const next = taskbarClockNow();
    if (next.time !== tbClock().time || next.date !== tbClock().date) tbClock.set(next);
  }, 1000);
  cleanup(() => clearInterval(tbClockTimer));
  const itemCenterX: Record<string, number> = {};
  const tileLocalRect: Record<string, { x: number; w: number }> = {};
  const sentMinTargets = new Map<number, string>();
  let macScrollOriginX = 0;
  let tbCenterX = 0;
  let tbScrollOriginX = 0;
  let tbScrollOffset = 0;
  let tbStartLocalX: number | null = null;
  const emitStartAnchorX = () => {
    if (tbStartLocalX !== null) {
      props.onStartAnchorX?.(Math.round(tbCenterX + tbStartLocalX));
    }
  };

  const predictMacMinTileRect = (
    w: WinInfo,
  ): { x: number; y: number; width: number; height: number } => {
    const a = liveArea();
    const allWins = windows();
    const minList = minimizedWindows();
    const alreadyMin = w.state === "minimized";

    let leftCount: number;
    let rightCount: number;
    let minSlot: number;

    if (alreadyMin) {
      leftCount = apps.length + unpinnedRunning().length;
      rightCount = minList.length + end.length;
      const idx = minList.findIndex((x) => x.id === w.id);
      minSlot = idx >= 0 ? idx : Math.max(0, minList.length - 1);
    } else {
      const isUnpinned = !props.items.some((it) => matches(it, w));
      leftCount = Math.max(0, apps.length + unpinnedRunning().length - (isUnpinned ? 1 : 0));
      rightCount = minList.length + 1 + end.length;
      const wIdx = allWins.findIndex((x) => x.id === w.id);
      minSlot = 0;
      if (wIdx >= 0) {
        for (let i = 0; i < wIdx; i++) {
          if (allWins[i].state === "minimized") minSlot++;
        }
      } else {
        minSlot = minList.length;
      }
    }

    const m = computeDockMetrics(leftCount, rightCount, a.width - 16);
    const dockX = a.x + Math.round((a.width - m.width) / 2);
    const dockY = a.y + a.height - m.height - dt().dockMarginBottom;
    const trackOrigin = 1 + m.padX + (m.overflow ? CHEVRON_W + SCROLL_TRACK_PAD : 0);
    // Offset from track start to the first minimized window tile on the right side of the separator.
    const rightStart = leftCount > 0 ? leftCount * m.icon + (leftCount + 1) * m.gap + 1 : 0;
    const slotLocalX = rightStart + minSlot * (m.icon + m.gap);

    let sx = dockX + trackOrigin + slotLocalX;
    if (m.overflow) {
      const maxScr = Math.max(0, m.contentWidth - m.viewportWidth);
      const scr = Math.min(scrollX(), maxScr);
      const minVisX = dockX + 1 + m.padX + CHEVRON_W;
      const maxVisX = dockX + m.width - 1 - m.padX - CHEVRON_W - m.icon;
      sx = Math.max(minVisX, Math.min(maxVisX, sx - scr));
    }

    const sy = dockY + (m.height - m.icon) / 2;
    return {
      x: Math.round(sx + 2),
      y: Math.round(sy + 4),
      width: Math.max(20, Math.round(m.icon - 4)),
      height: Math.max(20, Math.round(m.icon - 8)),
    };
  };

  const resolveWindowIconRect = (
    w: WinInfo,
  ): { x: number; y: number; width: number; height: number } | null => {
    const orig = dockOrigin();
    const tb = dt().dockLayout === "full-taskbar";
    const pinned = apps.find((it) => matches(it, w));
    if (tb) {
      // Windows 11 Taskbar: both minimize and restore anchor to the app's Taskbar icon.
      const key = pinned ? `tb:${pinned.id}` : `tb-run:${w.id}`;
      const local = tileLocalRect[key];
      if (!local || local.w <= 0) return null;
      const offsetX = tbWide() ? tbCenterX : tbCenterX + tbScrollOriginX - tbScrollOffset;
      const sx = Math.round(orig.x + offsetX + local.x);
      const sy = Math.round(orig.y + (TASKBAR_H - 40) / 2);
      return { x: sx, y: sy, width: Math.round(local.w), height: 40 };
    }
    // macOS Dock: minimized windows live as miniature tiles on the right side of the
    // separator, so both shrink-in and pop-out anchor to the window's right-tray tile.
    if (w.state === "minimized") {
      const local = tileLocalRect[`min:${w.id}`];
      if (local && local.w > 0) {
        const m = currentMetrics();
        const sx = Math.round(orig.x + macScrollOriginX + local.x - (m.overflow ? scrollX() : 0));
        const sy = Math.round(orig.y + (m.height - m.icon) / 2);
        return {
          x: sx + 2,
          y: sy + 4,
          width: Math.max(20, Math.round(local.w) - 4),
          height: Math.max(20, m.icon - 8),
        };
      }
    }
    return predictMacMinTileRect(w);
  };

  const syncWindowMinTarget = (w: WinInfo) => {
    const rect = resolveWindowIconRect(w);
    if (!rect) return;
    const sig = `${rect.x},${rect.y},${rect.width},${rect.height}`;
    if (sentMinTargets.get(w.id) === sig) return;
    sentMinTargets.set(w.id, sig);
    void wm.setMinTarget(w.id, rect);
  };

  const syncAllMinTargets = () => {
    const list = windows();
    const alive = new Set<number>();
    for (const w of list) {
      alive.add(w.id);
      syncWindowMinTarget(w);
    }
    for (const id of Array.from(sentMinTargets.keys())) {
      if (!alive.has(id)) sentMinTargets.delete(id);
    }
  };
  let scrollRef: {
    scrollTo?: (opts: { x?: number; y?: number; animated?: boolean }) => void;
  } | null = null;

  const dockMode = () => prefs().dockMode ?? "show";
  const dockMounted = signal(dockMode() === "show");
  let pointerInDock = false;
  let pointerInHotspot = false;
  let hideDelayTimer: ReturnType<typeof setTimeout> | null = null;
  let unmountTimer: ReturnType<typeof setTimeout> | null = null;
  let revealTimer: ReturnType<typeof setTimeout> | null = null;

  const clearDockTimers = () => {
    if (hideDelayTimer) {
      clearTimeout(hideDelayTimer);
      hideDelayTimer = null;
    }
    if (unmountTimer) {
      clearTimeout(unmountTimer);
      unmountTimer = null;
    }
    if (revealTimer) {
      clearTimeout(revealTimer);
      revealTimer = null;
    }
  };
  cleanup(clearDockTimers);

  const dt = () => resolveDockTheme(prefs());

  const syncBackdrop = () => {
    if (!dockMounted()) return;
    const c = dt();
    void setWindowBackdrop("dock", {
      style: c.backdropStyle,
      radius: c.backdropRadius,
      tint: c.backdropTint,
      cornerRadius: c.dockRadius,
    });
  };
  effect(() => {
    syncBackdrop();
  });
  const initTimer = setTimeout(syncBackdrop, 30);
  cleanup(() => clearTimeout(initTimer));

  /** Running non-minimized windows that do not match any pinned Dock item (macOS left tray). */
  const unpinnedRunning = (): WinInfo[] =>
    windows().filter(
      (w) =>
        !isShellAppId(w.app) &&
        w.state !== "minimized" &&
        !props.items.some((item) => matches(item, w)),
    );

  /** Unpinned windows shown on Windows 11 Taskbar (includes minimized so they stay anchored). */
  const taskbarUnpinned = (): WinInfo[] =>
    windows().filter(
      (w) => !isShellAppId(w.app) && !props.items.some((item) => matches(item, w)),
    );

  /** Every minimized window (pinned, unpinned, or dialog) shown in the right tray. */
  const minimizedWindows = (): WinInfo[] => windows().filter((w) => w.state === "minimized");

  const liveArea = (): Rect => display()?.safe ?? props.area;

  const currentMetrics = (): DockMetrics => {
    const leftCount = apps.length + unpinnedRunning().length;
    const rightCount = minimizedWindows().length + end.length;
    return computeDockMetrics(leftCount, rightCount, liveArea().width - 16);
  };

  const currentSize = () => {
    const m = currentMetrics();
    if (dt().dockLayout === "full-taskbar") {
      return { width: liveArea().width, height: TASKBAR_H };
    }
    return { width: m.width, height: m.height };
  };

  const maxScrollX = () => {
    const m = currentMetrics();
    return m.overflow ? Math.max(0, m.contentWidth - m.viewportWidth) : 0;
  };

  const canScrollLeft = () => currentMetrics().overflow && scrollX() > 1;
  const canScrollRight = () => currentMetrics().overflow && scrollX() < maxScrollX() - 1;

  const handleDockScroll = (e: { offset?: { x?: number } }) => {
    const next = Math.max(0, Math.min(maxScrollX(), Number(e?.offset?.x ?? 0)));
    if (Math.abs(next - scrollX()) >= 0.5) scrollX.set(next);
  };

  const stepScroll = (dir: -1 | 1) => {
    const m = currentMetrics();
    if (!m.overflow) return;
    const step = Math.max(m.icon + m.gap, Math.floor(m.viewportWidth * 0.65));
    const max = Math.max(0, m.contentWidth - m.viewportWidth);
    const next = Math.max(0, Math.min(max, Math.round(scrollX() + dir * step)));
    scrollRef?.scrollTo?.({ x: next, y: 0, animated: false });
    scrollX.set(next);
  };

  effect(() => {
    const max = maxScrollX();
    if (scrollX() > max) {
      scrollRef?.scrollTo?.({ x: max, y: 0, animated: false });
      scrollX.set(max);
    }
  });

  const dockOrigin = () => {
    const a = liveArea();
    const s = currentSize();
    const marginBottom = dt().dockMarginBottom;
    return {
      x: dt().dockLayout === "full-taskbar" ? a.x : a.x + Math.round((a.width - s.width) / 2),
      y: a.y + a.height - s.height - marginBottom,
    };
  };

  const hotspotBounds = () => {
    const a = liveArea();
    return {
      x: a.x,
      y: a.y + a.height - HOTSPOT_H,
      width: a.width,
      height: HOTSPOT_H,
    };
  };

  const slideOutOffset = () => currentSize().height + dt().dockMarginBottom + 24;

  const revealDock = () => {
    clearDockTimers();
    const wasMounted = dockMounted();
    if (!wasMounted) {
      dockMounted.set(true);
      const slideY = slideOutOffset();
      revealTimer = setTimeout(() => {
        revealTimer = null;
        syncBackdrop();
        void setWindowTransform("dock", { tx: 0, ty: slideY, opacity: 0, durationMs: 0 });
        setTimeout(() => {
          void setWindowTransform("dock", {
            tx: 0,
            ty: 0,
            opacity: 255,
            durationMs: SLIDE_ANIM_MS,
            ease: "out",
          });
        }, 16);
      }, 24);
    } else {
      void setWindowTransform("dock", {
        tx: 0,
        ty: 0,
        opacity: 255,
        durationMs: SLIDE_ANIM_MS,
        ease: "out",
      });
    }
  };

  const hideDockAnimated = () => {
    clearDockTimers();
    hovered.set(null);
    if (!dockMounted()) return;
    void setWindowTransform("dock", {
      tx: 0,
      ty: slideOutOffset(),
      opacity: 0,
      durationMs: SLIDE_ANIM_MS,
      ease: "out",
    });
    unmountTimer = setTimeout(() => {
      unmountTimer = null;
      if (!pointerInDock && !pointerInHotspot && dockMode() !== "show") {
        dockMounted.set(false);
      }
    }, SLIDE_ANIM_MS + 20);
  };

  const scheduleAutoHide = () => {
    if (dockMode() !== "auto-hide") return;
    if (pointerInDock || pointerInHotspot) return;
    if (hideDelayTimer) clearTimeout(hideDelayTimer);
    hideDelayTimer = setTimeout(() => {
      hideDelayTimer = null;
      if (dockMode() === "auto-hide" && !pointerInDock && !pointerInHotspot) {
        hideDockAnimated();
      }
    }, AUTO_HIDE_DELAY_MS);
  };

  let prevMode = dockMode();
  effect(() => {
    const mode = dockMode();
    if (mode === prevMode) return;
    prevMode = mode;
    if (mode === "show") {
      revealDock();
    } else {
      pointerInDock = false;
      pointerInHotspot = false;
      hideDockAnimated();
    }
  });

  // Clear pending launch state immediately when a matching window appears.
  effect(() => {
    const list = windows();
    const cur = launching();
    const entries = Object.entries(cur);
    if (entries.length === 0) return;
    const left = Object.fromEntries(
      entries.filter(([id]) => {
        const item = props.items.find((it) => it.id === id);
        return item === undefined || !list.some((w) => matches(item, w));
      }),
    );
    if (Object.keys(left).length !== entries.length) launching.set(left);
  });

  // Also clear stale launch states after LAUNCH_MS if the process failed silently.
  const timer = setInterval(() => {
    const cur = launching();
    if (Object.keys(cur).length === 0) return;
    const now = Date.now();
    const left = Object.fromEntries(Object.entries(cur).filter(([, at]) => now - at < LAUNCH_MS));
    if (Object.keys(left).length !== Object.keys(cur).length) launching.set(left);
  }, 500);
  cleanup(() => clearInterval(timer));

  // Keep the Dock panel resized and centered when items or display resolution change.
  let lastX = props.area.x + Math.round((props.area.width - initialSize.width) / 2);
  let lastY = props.area.y + props.area.height - initialSize.height - d.marginBottom;
  let lastWidth = initialSize.width;
  let lastHeight = initialSize.height;
  effect(() => {
    const mounted = dockMounted();
    const s = currentSize();
    const { x, y } = dockOrigin();
    if (!mounted) {
      lastX = x;
      lastY = y;
      lastWidth = s.width;
      lastHeight = s.height;
      return;
    }
    if (x === lastX && y === lastY && s.width === lastWidth && s.height === lastHeight) return;
    lastX = x;
    lastY = y;
    lastWidth = s.width;
    lastHeight = s.height;
    Window.get("dock")?.setBounds({
      origin: { x, y },
      size: s,
    });
  });

  // Keep the bottom-edge Auto-Hide hotspot aligned when resolution changes.
  let lastHotW = props.area.width;
  let lastHotY = props.area.y + props.area.height - HOTSPOT_H;
  effect(() => {
    if (dockMode() !== "auto-hide") return;
    const hb = hotspotBounds();
    if (hb.width === lastHotW && hb.y === lastHotY) return;
    lastHotW = hb.width;
    lastHotY = hb.y;
    Window.get("dock-hotspot")?.setBounds({
      origin: { x: hb.x, y: hb.y },
      size: { width: hb.width, height: hb.height },
    });
  });

  const tooltipBounds = () => {
    const h = hovered();
    const a = liveArea();
    const m = currentMetrics();
    const orig = dockOrigin();
    const tipW = h ? measureTooltipWidth(h.label) : 56;
    const tb = dt().dockLayout === "full-taskbar";
    const trackLeft = tb ? 10 + 170 : 1 + m.padX + (m.overflow ? CHEVRON_W : 0);
    const localCx = h ? itemCenterX[h.key] : undefined;
    const cx =
      localCx !== undefined
        ? orig.x + trackLeft + localCx - (!tb && m.overflow ? scrollX() : 0)
        : orig.x + (tb ? a.width : m.width) / 2;
    const x = Math.max(a.x + 8, Math.min(a.x + a.width - tipW - 8, Math.round(cx - tipW / 2)));
    const y = Math.max(a.y + 4, orig.y - TOOLTIP_H - d.tooltipGap);
    return { x, y, width: tipW, height: TOOLTIP_H };
  };

  effect(() => {
    const h = hovered();
    scrollX();
    if (!h) return;
    const tb = tooltipBounds();
    Window.get("dock-tooltip")?.setBounds({
      origin: { x: tb.x, y: tb.y },
      size: { width: tb.width, height: tb.height },
    });
  });

  const startLaunch = (item: DockItem) => {
    if (launching()[item.id] !== undefined) return;
    launching.set({ ...launching(), [item.id]: Date.now() });
    props.onLaunch(item).catch(() => {
      const { [item.id]: _, ...rest } = launching();
      launching.set(rest);
    });
  };

  effect(() => {
    // Re-sync every open window's Genie minimize/restore icon target whenever
    // windows, Dock/Taskbar geometry, scroll, or theme layout changes.
    windows();
    dockOrigin();
    currentMetrics();
    scrollX();
    dt();
    tbWide();
    syncAllMinTargets();
  });

  const pressPinned = (item: DockItem) => {
    const w = windowOf(item, windows());
    if (w !== null) {
      syncWindowMinTarget(w);
      // Authentic Windows 11 Taskbar behavior: clicking the focused window minimizes it.
      if (dt().dockLayout === "full-taskbar" && w.focused && w.state !== "minimized") {
        void wm.minimize(w.id);
        return;
      }
      const action = w.state === "minimized" ? wm.restore(w.id) : wm.activate(w.id);
      action.then((ok) => {
        if (!ok && windowOf(item, windows()) === null) startLaunch(item);
      });
      return;
    }
    startLaunch(item);
  };

  const setHover = (key: string, label: string) => hovered.set({ key, label });
  const clearHover = (key: string) => {
    if (hovered()?.key === key) hovered.set(null);
  };

  const pinnedIcon = (item: DockItem) => {
    const key = `app:${item.id}`;
    const running = () => windows().some((w) => matches(item, w));
    const pending = () => !running() && launching()[item.id] !== undefined;
    const isHovered = () => hovered()?.key === key;
    const iconSz = () => currentMetrics().icon;
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key] = e.bounds.origin.x + e.bounds.size.width / 2;
          tileLocalRect[key] = { x: e.bounds.origin.x, w: e.bounds.size.width };
          const w = windowOf(item, windows());
          if (w) syncWindowMinTarget(w);
        }}
        onPress={() => pressPinned(item)}
        onMouseEnter={() => setHover(key, item.label)}
        onMouseLeave={() => clearHover(key)}
        role="button"
        accessibilityLabel={item.label}
        class="active:opacity-70"
        style={{
          position: "relative",
          flexShrink: 0,
          width: iconSz(),
          height: iconSz() + DOT_SLOT_PAD * 2,
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <View
          style={{
            opacity: pending() ? 0.55 : 1,
            borderRadius: Math.round(iconSz() * 0.32),
            backgroundColor: isHovered() ? dt().iconHover : "transparent",
          }}
        >
          <Image src={appIcon(item.icon, item.label)} style={{ width: iconSz(), height: iconSz() }} />
        </View>
        {() => {
          if (!running()) return null;
          const c = dt();
          const focused = windows().some((w) => matches(item, w) && w.focused);
          if (c.dockIndicator === "pill-bar") {
            return (
              <View
                style={{
                  position: "absolute",
                  bottom: 0,
                  width: focused ? 16 : 6,
                  height: 3,
                  borderRadius: 1.5,
                  backgroundColor: focused ? c.dockDotActive : c.dotColor,
                }}
              />
            );
          }
          return (
            <View
              style={{
                position: "absolute",
                bottom: 0,
                width: d.dot,
                height: d.dot,
                borderRadius: d.dot / 2,
                backgroundColor: c.dotColor,
              }}
            />
          );
        }}
      </View>
    );
  };

  const unpinnedTile = (win: () => WinInfo) => {
    const key = () => `run:${win().id}`;
    const label = () => win().title || win().app;
    const isHovered = () => hovered()?.key === key();
    const iconSz = () => currentMetrics().icon;
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key()] = e.bounds.origin.x + e.bounds.size.width / 2;
          tileLocalRect[key()] = { x: e.bounds.origin.x, w: e.bounds.size.width };
          syncWindowMinTarget(win());
        }}
        onPress={() => wm.activate(win().id)}
        onMouseEnter={() => setHover(key(), label())}
        onMouseLeave={() => clearHover(key())}
        role="button"
        accessibilityLabel={label()}
        class="active:opacity-70"
        style={{
          position: "relative",
          flexShrink: 0,
          width: iconSz(),
          height: iconSz() + DOT_SLOT_PAD * 2,
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <View
          style={{
            borderRadius: Math.round(iconSz() * 0.32),
            backgroundColor: isHovered() ? dt().iconHover : "transparent",
          }}
        >
          <AppIconTile
            icon={windowIconProps(win(), props.items).icon}
            name={windowIconProps(win(), props.items).name}
            iconFile={windowIconProps(win(), props.items).iconFile}
            accent={windowIconProps(win(), props.items).accent}
            size={iconSz()}
          />
        </View>
        {() => {
          const c = dt();
          const focused = win().focused;
          if (c.dockIndicator === "pill-bar") {
            return (
              <View
                style={{
                  position: "absolute",
                  bottom: 0,
                  width: focused ? 16 : 6,
                  height: 3,
                  borderRadius: 1.5,
                  backgroundColor: focused ? c.dockDotActive : c.dotColor,
                }}
              />
            );
          }
          return (
            <View
              style={{
                position: "absolute",
                bottom: 0,
                width: d.dot,
                height: d.dot,
                borderRadius: d.dot / 2,
                backgroundColor: c.dotColor,
              }}
            />
          );
        }}
      </View>
    );
  };

  const minimizedTile = (win: () => WinInfo) => {
    const key = () => `min:${win().id}`;
    const label = () => win().title || win().app;
    const isHovered = () => hovered()?.key === key();
    const iconSz = () => currentMetrics().icon;
    const badgeSz = () => Math.max(18, Math.round(iconSz() * 0.52));
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key()] = e.bounds.origin.x + e.bounds.size.width / 2;
          tileLocalRect[key()] = { x: e.bounds.origin.x, w: e.bounds.size.width };
          syncWindowMinTarget(win());
        }}
        onPress={() => {
          clearHover(key());
          syncWindowMinTarget(win());
          wm.restore(win().id);
        }}
        onMouseEnter={() => setHover(key(), label())}
        onMouseLeave={() => clearHover(key())}
        role="button"
        accessibilityLabel={`Restore ${label()}`}
        class="active:opacity-70"
        style={{
          flexShrink: 0,
          width: iconSz(),
          height: iconSz() + DOT_SLOT_PAD * 2,
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        {/* Miniature macOS window card with titlebar dots and app icon badge */}
        <View
          style={{
            width: iconSz(),
            height: iconSz(),
            paddingTop: 5,
            paddingBottom: 3,
            paddingHorizontal: 2,
            justifyContent: "center",
            alignItems: "center",
          }}
        >
          <View
            style={{
              width: iconSz() - 4,
              height: iconSz() - 10,
              borderRadius: 8,
              borderWidth: 1,
              borderColor: isHovered() ? dt().miniBorderHover : dt().miniBorder,
              backgroundColor: isHovered() ? dt().miniBgHover : dt().miniBg,
              overflow: "hidden",
            }}
          >
            {/* Mini title bar with traffic lights */}
            <View
              style={{
                height: 10,
                flexDirection: "row",
                alignItems: "center",
                gap: 3,
                paddingHorizontal: 4,
                backgroundColor: dt().miniTitleBg,
                borderBottomWidth: 1,
                borderColor: dt().miniDivider,
              }}
            >
              <View style={{ width: 3.5, height: 3.5, borderRadius: 2, backgroundColor: dt().isPixel ? "#00FF41" : "#FF5F57" }} />
              <View style={{ width: 3.5, height: 3.5, borderRadius: 2, backgroundColor: dt().isPixel ? "#18B844" : "#FEBC2E" }} />
              <View style={{ width: 3.5, height: 3.5, borderRadius: 2, backgroundColor: dt().isPixel ? "#0C7A2B" : "#28C840" }} />
            </View>
            {/* Mini window body + bottom-right app badge */}
            <View
              style={{
                flex: 1,
                padding: 3,
                justifyContent: "space-between",
              }}
            >
              <View style={{ gap: 2 }}>
                <View style={{ width: Math.round(iconSz() * 0.54), height: 2.5, borderRadius: 1.5, backgroundColor: dt().miniLine1 }} />
                <View style={{ width: Math.round(iconSz() * 0.38), height: 2.5, borderRadius: 1.5, backgroundColor: dt().miniLine2 }} />
              </View>
              <View style={{ alignItems: "flex-end" }}>
                <AppIconTile
                  icon={windowIconProps(win(), props.items).icon}
                  name={windowIconProps(win(), props.items).name}
                  iconFile={windowIconProps(win(), props.items).iconFile}
                  accent={windowIconProps(win(), props.items).accent}
                  size={badgeSz()}
                  borderRadius={6}
                />
              </View>
            </View>
          </View>
        </View>
      </View>
    );
  };

  const showSeparator = () =>
    apps.length + unpinnedRunning().length > 0 && minimizedWindows().length + end.length > 0;

  const isTaskbar = () => dt().dockLayout === "full-taskbar";
  const tbWide = () => liveArea().width >= 1040;
  const tbCompact = () => liveArea().width < 700;
  const tbFg = () => (dt().isLight ? "#1A1A1A" : "#F3F3F3");
  const tbMuted = () => (dt().isLight ? "#5F5F5F" : "#A6A6A6");
  const tbTileActive = () => (dt().isLight ? "#00000010" : "#FFFFFF16");
  const tbTileBorder = () => (dt().isLight ? "#00000018" : "#FFFFFF1A");
  const tbTileHover = () => (dt().isLight ? "#0000000B" : "#FFFFFF10");

  const cycleIme = () => {
    const st = imeState();
    const list = st.sources;
    if (!list || list.length < 2) return;
    const idx = list.findIndex((s) => s.id === st.activeSourceId);
    const next = list[(idx + 1) % list.length];
    if (next) void selectImeSource(next.id);
  };

  const imeShortLabel = () => {
    const st = imeState();
    const active = st.sources.find((s) => s.id === st.activeSourceId);
    const raw = active?.badge || active?.name || "EN";
    return raw.length > 3 ? raw.slice(0, 2).toUpperCase() : raw;
  };

  const taskbarPinnedTile = (item: DockItem) => {
    const key = `tb:${item.id}`;
    const runningWin = () => windowOf(item, windows());
    const running = () => runningWin() !== null;
    const focused = () => Boolean(runningWin()?.focused);
    const pending = () => !running() && launching()[item.id] !== undefined;
    const isHov = () => hovered()?.key === key;
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key] = e.bounds.origin.x + e.bounds.size.width / 2;
          tileLocalRect[key] = { x: e.bounds.origin.x, w: e.bounds.size.width };
          const w = windowOf(item, windows());
          if (w) syncWindowMinTarget(w);
        }}
        onPress={() => pressPinned(item)}
        onMouseEnter={() => setHover(key, item.label)}
        onMouseLeave={() => clearHover(key)}
        role="button"
        accessibilityLabel={item.label}
        class="active:opacity-75"
        style={{
          position: "relative",
          width: 40,
          height: 40,
          borderRadius: 4,
          borderWidth: focused() ? 1 : 0,
          borderColor: focused() ? tbTileBorder() : "transparent",
          backgroundColor: focused()
            ? tbTileActive()
            : isHov()
              ? tbTileHover()
              : "transparent",
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <View style={{ opacity: pending() ? 0.55 : 1 }}>
          <Image src={appIcon(item.icon)} style={{ width: 25, height: 25, borderRadius: 5 }} />
        </View>
        <If when={running()}>
          <View
            style={{
              position: "absolute",
              bottom: 2,
              width: focused() ? 16 : 6,
              height: 3,
              borderRadius: 1.5,
              backgroundColor: focused() ? dt().dockDotActive : dt().dotColor,
            }}
          />
        </If>
      </View>
    );
  };

  const taskbarUnpinnedTile = (win: () => WinInfo) => {
    const key = () => `tb-run:${win().id}`;
    const focused = () => win().focused;
    const isHov = () => hovered()?.key === key();
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key()] = e.bounds.origin.x + e.bounds.size.width / 2;
          tileLocalRect[key()] = { x: e.bounds.origin.x, w: e.bounds.size.width };
          syncWindowMinTarget(win());
        }}
        onPress={() => {
          const w = win();
          syncWindowMinTarget(w);
          if (w.state === "minimized") void wm.restore(w.id);
          else if (w.focused) void wm.minimize(w.id);
          else void wm.activate(w.id);
        }}
        onMouseEnter={() => setHover(key(), win().title || win().app)}
        onMouseLeave={() => clearHover(key())}
        role="button"
        accessibilityLabel={win().title || win().app}
        class="active:opacity-75"
        style={{
          position: "relative",
          width: 40,
          height: 40,
          borderRadius: 4,
          borderWidth: focused() ? 1 : 0,
          borderColor: focused() ? tbTileBorder() : "transparent",
          backgroundColor: focused()
            ? tbTileActive()
            : isHov()
              ? tbTileHover()
              : "transparent",
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <AppIconTile
          icon={windowIconProps(win(), props.items).icon}
          name={windowIconProps(win(), props.items).name}
          iconFile={windowIconProps(win(), props.items).iconFile}
          accent={windowIconProps(win(), props.items).accent}
          size={25}
          borderRadius={5}
        />
        <View
          style={{
            position: "absolute",
            bottom: 2,
            width: focused() ? 16 : 6,
            height: 3,
            borderRadius: 1.5,
            backgroundColor: focused() ? dt().dockDotActive : dt().dotColor,
          }}
        />
      </View>
    );
  };

  const openWeatherOrAbout = () => {
    const weatherItem = props.items.find((i) => i.id === "weather" || i.icon === "weather");
    if (weatherItem) pressPinned(weatherItem);
    else props.onAbout?.();
  };

  return (
    <>
      <If when={dockMode() === "auto-hide"}>
        <Window
          id="dock-hotspot"
          kind="panel"
          frame="none"
          defaultPosition={{ x: hotspotBounds().x, y: hotspotBounds().y }}
          defaultSize={{ width: hotspotBounds().width, height: hotspotBounds().height }}
          transparent
          focusable={false}
          movable={false}
          resizable={false}
          taskbar={false}
          closable={false}
        >
          <View
            onMouseEnter={() => {
              pointerInHotspot = true;
              revealDock();
            }}
            onMouseLeave={() => {
              pointerInHotspot = false;
              scheduleAutoHide();
            }}
            style={{ flex: 1, backgroundColor: "#00000001" }}
          />
        </Window>
      </If>
      <If when={dockMounted()}>
        <Window
          id="dock"
          kind="panel"
          frame="none"
          defaultPosition={dockOrigin()}
          defaultSize={currentSize()}
          transparent
          focusable={false}
          movable={false}
          resizable={false}
          taskbar={false}
          closable={false}
        >
          <View
            onMouseEnter={() => {
              pointerInDock = true;
              if (dockMode() === "auto-hide") {
                if (hideDelayTimer) {
                  clearTimeout(hideDelayTimer);
                  hideDelayTimer = null;
                }
                if (unmountTimer) {
                  clearTimeout(unmountTimer);
                  unmountTimer = null;
                  void setWindowTransform("dock", {
                    tx: 0,
                    ty: 0,
                    opacity: 255,
                    durationMs: SLIDE_ANIM_MS,
                    ease: "out",
                  });
                }
              }
            }}
            onMouseLeave={() => {
              pointerInDock = false;
              scheduleAutoHide();
            }}
            style={{
              flex: 1,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: isTaskbar() ? "space-between" : "center",
              paddingHorizontal: isTaskbar() ? 10 : currentMetrics().padX,
              borderRadius: dt().dockRadius,
              borderWidth: isTaskbar() ? 0 : 1,
              borderTopWidth: 1,
              borderColor: dt().border,
              backgroundColor: dt().bg,
              overflow: "hidden",
            }}
          >
            <If when={isTaskbar()}>
              {/* ── Windows 11 Left Widgets / Status Zone (hidden on narrow Pad/Phone widths) ── */}
              <If when={tbWide()}>
                <View style={{ width: 156, flexShrink: 0, flexDirection: "row", alignItems: "center" }}>
                  <View
                    role="button"
                    accessibilityLabel="Widgets"
                    onPress={openWeatherOrAbout}
                    hoverStyle={{ backgroundColor: tbTileHover() }}
                    style={{
                      height: 38,
                      paddingHorizontal: 10,
                      borderRadius: 4,
                      flexDirection: "row",
                      alignItems: "center",
                      gap: 8,
                    }}
                  >
                    <Image src={iconWeather} style={{ width: 20, height: 20 }} />
                    <View style={{ flexDirection: "column" }}>
                      <Text style={{ fontSize: 11, fontWeight: "600", color: tbFg() }}>24°C</Text>
                      <Text style={{ fontSize: 10, color: tbMuted() }}>Mostly sunny</Text>
                    </View>
                  </View>
                </View>
              </If>

              {/* ── Windows 11 Center Start + Search + Compact App Tiles (horizontally scrollable on small screens) ── */}
              <View
                onLayout={(e: { bounds: { origin: { x: number } } }) => {
                  tbCenterX = e.bounds.origin.x;
                  emitStartAnchorX();
                  syncAllMinTargets();
                }}
                style={{
                  flex: 1,
                  minWidth: 0,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: tbCompact() ? "flex-start" : "center",
                  gap: tbCompact() ? 2 : 4,
                }}
              >
                <If when={dt().taskbarStart}>
                  <View
                    role="button"
                    accessibilityLabel="Start"
                    onLayout={(e: { bounds: { origin: { x: number } } }) => {
                      tbStartLocalX = e.bounds.origin.x;
                      emitStartAnchorX();
                    }}
                    onPress={() => props.onToggleStartMenu?.()}
                    hoverStyle={{ backgroundColor: tbTileHover() }}
                    style={{
                      flexShrink: 0,
                      width: tbCompact() ? 36 : 40,
                      height: tbCompact() ? 36 : 40,
                      borderRadius: 4,
                      borderWidth: props.startMenuOpen?.() ? 1 : 0,
                      borderColor: props.startMenuOpen?.() ? tbTileBorder() : "transparent",
                      backgroundColor: props.startMenuOpen?.() ? tbTileActive() : "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Image src={WIN11_START_LOGO} style={{ width: tbCompact() ? 20 : 22, height: tbCompact() ? 20 : 22 }} />
                  </View>
                  <If when={tbWide()}>
                    <View
                      role="button"
                      accessibilityLabel="Search"
                      onPress={() => props.onToggleStartMenu?.()}
                      hoverStyle={{ backgroundColor: tbTileActive() }}
                      style={{
                        flexShrink: 0,
                        width: 118,
                        height: 30,
                        marginHorizontal: 3,
                        paddingHorizontal: 11,
                        borderRadius: 15,
                        backgroundColor: dt().isLight ? "#0000000D" : "#FFFFFF12",
                        borderWidth: 1,
                        borderColor: tbTileBorder(),
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 8,
                      }}
                    >
                      <Image src={iconSearch(tbMuted())} style={{ width: 13, height: 13 }} />
                      <Text style={{ fontSize: 12, color: tbMuted() }}>Search</Text>
                    </View>
                  </If>
                  <If when={!tbWide()}>
                    <View
                      role="button"
                      accessibilityLabel="Search"
                      onPress={() => props.onToggleStartMenu?.()}
                      hoverStyle={{ backgroundColor: tbTileHover() }}
                      style={{
                        flexShrink: 0,
                        width: 34,
                        height: 36,
                        borderRadius: 4,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Image src={iconSearch(tbFg())} style={{ width: 15, height: 15 }} />
                    </View>
                  </If>
                </If>
                <If when={tbWide()}>
                  <Each of={apps}>{(item) => taskbarPinnedTile(item())}</Each>
                  <Each of={taskbarUnpinned()}>{(win) => taskbarUnpinnedTile(win)}</Each>
                </If>
                <If when={!tbWide()}>
                  <Scroll
                    horizontal={true}
                    scrollbar={false}
                    onLayout={(e: { bounds: { origin: { x: number } } }) => {
                      tbScrollOriginX = e.bounds.origin.x;
                      syncAllMinTargets();
                    }}
                    onScroll={(e: { offset?: { x?: number } }) => {
                      tbScrollOffset = e?.offset?.x ?? 0;
                      syncAllMinTargets();
                    }}
                    style={{ flex: 1, minWidth: 0, height: TASKBAR_H - 2 }}
                  >
                    <View
                      style={{
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 3,
                        height: TASKBAR_H - 2,
                      }}
                    >
                      <Each of={apps}>{(item) => taskbarPinnedTile(item())}</Each>
                      <Each of={taskbarUnpinned()}>{(win) => taskbarUnpinnedTile(win)}</Each>
                    </View>
                  </Scroll>
                </If>
              </View>

              {/* ── Windows 11 Right System Tray (IME + Quick Settings + Clock) ── */}
              <View
                style={{
                  width: tbWide() ? 168 : undefined,
                  flexShrink: 0,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "flex-end",
                  gap: 2,
                }}
              >
                <If when={dt().taskbarTray}>
                  <If when={!tbCompact()}>
                    <View
                      role="button"
                      accessibilityLabel="Input Method"
                      onPress={cycleIme}
                      hoverStyle={{ backgroundColor: tbTileHover() }}
                      style={{
                        height: 38,
                        minWidth: 28,
                        paddingHorizontal: 6,
                        borderRadius: 4,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text style={{ fontSize: 11, fontWeight: "600", color: tbFg() }}>
                        {imeShortLabel()}
                      </Text>
                    </View>
                  </If>
                  <View
                    role="button"
                    accessibilityLabel="Quick Settings"
                    onPress={() => props.onToggleControlCenter?.()}
                    hoverStyle={{ backgroundColor: tbTileHover() }}
                    style={{
                      height: 38,
                      paddingHorizontal: tbCompact() ? 6 : 8,
                      borderRadius: 4,
                      borderWidth: props.controlCenterOpen?.() ? 1 : 0,
                      borderColor: props.controlCenterOpen?.() ? tbTileBorder() : "transparent",
                      backgroundColor: props.controlCenterOpen?.() ? tbTileActive() : "transparent",
                      flexDirection: "row",
                      alignItems: "center",
                      gap: tbCompact() ? 4 : 6,
                    }}
                  >
                    <Image src={iconWifi(tbFg())} style={{ width: 14, height: 14 }} />
                    <If when={!tbCompact()}>
                      <Image src={iconSpeaker(tbFg())} style={{ width: 14, height: 14 }} />
                    </If>
                    <Image src={iconBattery(tbFg())} style={{ width: 15, height: 15 }} />
                  </View>
                  <View
                    role="button"
                    accessibilityLabel="Clock and Notifications"
                    onPress={() => props.onToggleControlCenter?.()}
                    hoverStyle={{ backgroundColor: tbTileHover() }}
                    style={{
                      height: 38,
                      paddingHorizontal: tbCompact() ? 5 : 8,
                      borderRadius: 4,
                      flexDirection: "column",
                      alignItems: "flex-end",
                      justifyContent: "center",
                    }}
                  >
                    <Text style={{ fontSize: 11.5, fontWeight: "500", color: tbFg() }}>
                      {tbClock().time}
                    </Text>
                    <If when={!tbCompact()}>
                      <Text style={{ fontSize: 10.5, color: tbFg() }}>
                        {tbClock().date}
                      </Text>
                    </If>
                  </View>
                </If>
              </View>
            </If>
            <If when={!isTaskbar()}>
              <If when={currentMetrics().overflow}>
                <View
                  role="button"
                  accessibilityLabel="Scroll Dock Left"
                  onPress={() => stepScroll(-1)}
                  class="active:opacity-60"
                  style={{
                    flexShrink: 0,
                    width: CHEVRON_W,
                    height: currentMetrics().icon,
                    alignItems: "center",
                    justifyContent: "center",
                    borderRadius: 8,
                    opacity: canScrollLeft() ? 0.92 : 0.28,
                  }}
                >
                  <Text style={{ fontSize: 18, fontWeight: "bold", color: dt().dotColor }}>‹</Text>
                </View>
              </If>
              <Scroll
                ref={(r: {
                  scrollTo?: (opts: { x?: number; y?: number; animated?: boolean }) => void;
                } | null) => {
                  scrollRef = r;
                }}
                horizontal={true}
                scrollbar={false}
                onLayout={(e: { bounds: { origin: { x: number } } }) => {
                  macScrollOriginX = e.bounds.origin.x;
                  syncAllMinTargets();
                }}
                onScroll={handleDockScroll}
                style={{
                  flex: 1,
                  height: currentMetrics().height - 2,
                }}
              >
                <View
                  style={{
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: currentMetrics().overflow ? "flex-start" : "center",
                    gap: currentMetrics().gap,
                    paddingHorizontal: currentMetrics().overflow ? SCROLL_TRACK_PAD : 0,
                    width: currentMetrics().overflow ? currentMetrics().contentWidth : "100%",
                    height: currentMetrics().height - 2,
                  }}
                >
                  <Each of={apps}>{(item) => pinnedIcon(item())}</Each>
                  <Each of={unpinnedRunning()}>{(win) => unpinnedTile(win)}</Each>
                  <If when={showSeparator()}>
                    <View
                      style={{
                        flexShrink: 0,
                        width: 1,
                        height: Math.max(24, currentMetrics().icon - 8),
                        backgroundColor: dt().separator,
                      }}
                    />
                  </If>
                  <Each of={minimizedWindows()}>{(win) => minimizedTile(win)}</Each>
                  <Each of={end}>{(item) => pinnedIcon(item())}</Each>
                </View>
              </Scroll>
              <If when={currentMetrics().overflow}>
                <View
                  role="button"
                  accessibilityLabel="Scroll Dock Right"
                  onPress={() => stepScroll(1)}
                  class="active:opacity-60"
                  style={{
                    flexShrink: 0,
                    width: CHEVRON_W,
                    height: currentMetrics().icon,
                    alignItems: "center",
                    justifyContent: "center",
                    borderRadius: 8,
                    opacity: canScrollRight() ? 0.92 : 0.28,
                  }}
                >
                  <Text style={{ fontSize: 18, fontWeight: "bold", color: dt().dotColor }}>›</Text>
                </View>
              </If>
            </If>
          </View>
        </Window>
      </If>
      <If when={dockMounted() && hovered() !== null}>
        <Window
          id="dock-tooltip"
          kind="panel"
          frame="none"
          defaultPosition={{ x: tooltipBounds().x, y: tooltipBounds().y }}
          defaultSize={{ width: tooltipBounds().width, height: tooltipBounds().height }}
          transparent
          focusable={false}
          movable={false}
          resizable={false}
          taskbar={false}
          closable={false}
        >
          <View
            style={{
              flex: 1,
              borderRadius: 6,
              paddingHorizontal: 8,
              alignItems: "center",
              justifyContent: "center",
              backgroundColor: dt().tooltipBg,
              borderWidth: 1,
              borderColor: dt().tooltipBorder,
            }}
          >
            <Text numberOfLines={1} style={{ fontSize: 12, color: dt().tooltipText }}>
              {hovered()?.label ?? ""}
            </Text>
          </View>
        </Window>
      </If>
    </>
  );
}
