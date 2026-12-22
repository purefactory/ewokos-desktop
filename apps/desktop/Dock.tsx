// The Dock: a transparent panel centered at the bottom of the display, a
// frosted pill of app icons in it. A dot marks a running app; a press
// brings its newest window forward (restoring it when minimized), or
// launches it. Minimized windows appear as miniature window tiles between
// the separator and Trash; pressing a tile restores that exact window.

import { cleanup, effect, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { type DockItem, matches } from "./config";
import { appIcon } from "./icons";
import { isShellAppId } from "./MenuBar";
import { AppIconTile } from "./shared/AppIcon";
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

export function dockSize(
  leftCount: number,
  rightCount: number,
  maxWidth?: number,
): { width: number; height: number } {
  const n = leftCount + rightCount;
  const hasSep = leftCount > 0 && rightCount > 0;
  let width = d.padX * 2 + n * d.icon + Math.max(0, n - 1) * d.gap + (hasSep ? d.gap + 1 : 0);
  if (maxWidth !== undefined && maxWidth > 0) width = Math.min(width, maxWidth);
  return { width, height: d.padY * 2 + d.icon + d.dotRow };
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
}) {
  const apps = props.items.filter((i) => i.section === "apps");
  const end = props.items.filter((i) => i.section === "end");
  const initialSize = dockSize(apps.length, end.length, props.area.width - 16);

  const launching = signal<Record<string, number>>({});
  const hovered = signal<HoverTarget | null>(null);
  const itemCenterX: Record<string, number> = {};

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
      cornerRadius: d.radius,
    });
  };
  effect(() => {
    syncBackdrop();
  });
  const initTimer = setTimeout(syncBackdrop, 30);
  cleanup(() => clearTimeout(initTimer));

  /** Running non-minimized windows that do not match any pinned Dock item. */
  const unpinnedRunning = (): WinInfo[] =>
    windows().filter(
      (w) =>
        !isShellAppId(w.app) &&
        w.state !== "minimized" &&
        !props.items.some((item) => matches(item, w)),
    );

  /** Every minimized window (pinned, unpinned, or dialog) shown in the right tray. */
  const minimizedWindows = (): WinInfo[] => windows().filter((w) => w.state === "minimized");

  const liveArea = (): Rect => display()?.safe ?? props.area;

  const currentSize = () => {
    const leftCount = apps.length + unpinnedRunning().length;
    const rightCount = minimizedWindows().length + end.length;
    return dockSize(leftCount, rightCount, liveArea().width - 16);
  };

  const dockOrigin = () => {
    const a = liveArea();
    const s = currentSize();
    return {
      x: a.x + Math.round((a.width - s.width) / 2),
      y: a.y + a.height - s.height - d.marginBottom,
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

  const slideOutOffset = () => currentSize().height + d.marginBottom + 24;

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
    const s = currentSize();
    const orig = dockOrigin();
    const tipW = h ? measureTooltipWidth(h.label) : 56;
    const cx = orig.x + (h ? (itemCenterX[h.key] ?? s.width / 2) : s.width / 2);
    const x = Math.max(a.x + 8, Math.min(a.x + a.width - tipW - 8, Math.round(cx - tipW / 2)));
    const y = Math.max(a.y + 4, orig.y - TOOLTIP_H - d.tooltipGap);
    return { x, y, width: tipW, height: TOOLTIP_H };
  };

  effect(() => {
    const h = hovered();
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

  const pressPinned = (item: DockItem) => {
    const w = windowOf(item, windows());
    if (w !== null) {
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
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key] = e.bounds.origin.x + e.bounds.size.width / 2;
        }}
        onPress={() => pressPinned(item)}
        onMouseEnter={() => setHover(key, item.label)}
        onMouseLeave={() => clearHover(key)}
        role="button"
        accessibilityLabel={item.label}
        class="active:opacity-70"
        style={{
          position: "relative",
          width: d.icon,
          height: d.icon,
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <View
          style={{
            opacity: pending() ? 0.55 : 1,
            borderRadius: 20,
            backgroundColor: isHovered() ? dt().iconHover : "transparent",
          }}
        >
          <Image src={appIcon(item.icon, item.label)} style={{ width: d.icon, height: d.icon }} />
        </View>
        {() =>
          running() ? (
            <View
              style={{
                position: "absolute",
                bottom: -7,
                width: d.dot,
                height: d.dot,
                borderRadius: d.dot / 2,
                backgroundColor: dt().dotColor,
              }}
            />
          ) : null
        }
      </View>
    );
  };

  const unpinnedTile = (win: () => WinInfo) => {
    const key = () => `run:${win().id}`;
    const label = () => win().title || win().app;
    const isHovered = () => hovered()?.key === key();
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key()] = e.bounds.origin.x + e.bounds.size.width / 2;
        }}
        onPress={() => wm.activate(win().id)}
        onMouseEnter={() => setHover(key(), label())}
        onMouseLeave={() => clearHover(key())}
        role="button"
        accessibilityLabel={label()}
        class="active:opacity-70"
        style={{
          position: "relative",
          width: d.icon,
          height: d.icon,
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <View
          style={{
            borderRadius: 20,
            backgroundColor: isHovered() ? dt().iconHover : "transparent",
          }}
        >
          <AppIconTile
            icon={windowIconProps(win(), props.items).icon}
            name={windowIconProps(win(), props.items).name}
            iconFile={windowIconProps(win(), props.items).iconFile}
            accent={windowIconProps(win(), props.items).accent}
            size={d.icon}
          />
        </View>
        <View
          style={{
            position: "absolute",
            bottom: -7,
            width: d.dot,
            height: d.dot,
            borderRadius: d.dot / 2,
            backgroundColor: dt().dotColor,
          }}
        />
      </View>
    );
  };

  const minimizedTile = (win: () => WinInfo) => {
    const key = () => `min:${win().id}`;
    const label = () => win().title || win().app;
    const isHovered = () => hovered()?.key === key();
    return (
      <View
        onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
          itemCenterX[key()] = e.bounds.origin.x + e.bounds.size.width / 2;
        }}
        onPress={() => {
          clearHover(key());
          wm.restore(win().id);
        }}
        onMouseEnter={() => setHover(key(), label())}
        onMouseLeave={() => clearHover(key())}
        role="button"
        accessibilityLabel={`Restore ${label()}`}
        class="active:opacity-70"
        style={{ width: d.icon, alignItems: "center" }}
      >
        {/* Miniature macOS window card with titlebar dots and app icon badge */}
        <View
          style={{
            width: d.icon,
            height: d.icon,
            paddingTop: 6,
            paddingBottom: 4,
            paddingHorizontal: 2,
            justifyContent: "center",
            alignItems: "center",
          }}
        >
          <View
            style={{
              width: d.icon - 4,
              height: d.icon - 12,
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
                height: 11,
                flexDirection: "row",
                alignItems: "center",
                gap: 3,
                paddingHorizontal: 5,
                backgroundColor: dt().miniTitleBg,
                borderBottomWidth: 1,
                borderColor: dt().miniDivider,
              }}
            >
              <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: dt().isPixel ? "#00FF41" : "#FF5F57" }} />
              <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: dt().isPixel ? "#18B844" : "#FEBC2E" }} />
              <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: dt().isPixel ? "#0C7A2B" : "#28C840" }} />
            </View>
            {/* Mini window body + bottom-right app badge */}
            <View
              style={{
                flex: 1,
                padding: 4,
                justifyContent: "space-between",
              }}
            >
              <View style={{ gap: 3 }}>
                <View style={{ width: 28, height: 3, borderRadius: 1.5, backgroundColor: dt().miniLine1 }} />
                <View style={{ width: 20, height: 3, borderRadius: 1.5, backgroundColor: dt().miniLine2 }} />
              </View>
              <View style={{ alignItems: "flex-end" }}>
                <AppIconTile
                  icon={windowIconProps(win(), props.items).icon}
                  name={windowIconProps(win(), props.items).name}
                  iconFile={windowIconProps(win(), props.items).iconFile}
                  accent={windowIconProps(win(), props.items).accent}
                  size={26}
                  borderRadius={7}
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
              justifyContent: "center",
              gap: d.gap,
              paddingHorizontal: d.padX,
              paddingVertical: d.padY,
              borderRadius: d.radius,
              borderWidth: 1,
              borderColor: dt().border,
              backgroundColor: dt().bg,
            }}
          >
            <Each of={apps}>{(item) => pinnedIcon(item())}</Each>
            <Each of={unpinnedRunning()}>{(win) => unpinnedTile(win)}</Each>
            <If when={showSeparator()}>
              <View
                style={{
                  width: 1,
                  alignSelf: "stretch",
                  marginVertical: 4,
                  backgroundColor: dt().separator,
                }}
              />
            </If>
            <Each of={minimizedWindows()}>{(win) => minimizedTile(win)}</Each>
            <Each of={end}>{(item) => pinnedIcon(item())}</Each>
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
