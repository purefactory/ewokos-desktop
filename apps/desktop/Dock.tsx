// The Dock: a transparent panel centered at the bottom of the display, a
// frosted pill of app icons in it. A dot marks a running app; a press
// brings its newest window forward (restoring it when minimized), or
// launches it. Minimized windows appear as miniature window tiles between
// the separator and Trash; pressing a tile restores that exact window.

import { cleanup, effect, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { type DockItem, matches } from "./config";
import { appIcon } from "./icons";
import { SHELL_APP_ID } from "./MenuBar";
import { type Rect, prefs, type WinInfo, windows, wm } from "./system";
import { theme } from "./theme";

const d = theme.dock;
/** How long an icon pulses after a launch with no window yet. */
const LAUNCH_MS = 8000;

export function dockSize(
  leftCount: number,
  rightCount: number,
  maxWidth?: number,
): { width: number; height: number } {
  const n = leftCount + rightCount;
  const hasSep = leftCount > 0 && rightCount > 0;
  let width = d.padX * 2 + n * d.icon + Math.max(0, n - 1) * d.gap + (hasSep ? d.gap + 1 : 0);
  if (maxWidth !== undefined && maxWidth > 0) width = Math.min(width, maxWidth);
  return { width, height: d.headroom + d.padY * 2 + d.icon + d.dotRow };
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

function iconForWindow(w: WinInfo, items: DockItem[]): string {
  const pinned = items.find((i) => matches(i, w));
  if (pinned) return appIcon(pinned.icon, pinned.label);
  return appIcon(w.app, w.title || w.app);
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

  /** Running non-minimized windows that do not match any pinned Dock item. */
  const unpinnedRunning = (): WinInfo[] =>
    windows().filter(
      (w) =>
        w.app !== SHELL_APP_ID &&
        w.state !== "minimized" &&
        !props.items.some((item) => matches(item, w)),
    );

  /** Every minimized window (pinned, unpinned, or dialog) shown in the right tray. */
  const minimizedWindows = (): WinInfo[] => windows().filter((w) => w.state === "minimized");

  const currentSize = () => {
    const leftCount = apps.length + unpinnedRunning().length;
    const rightCount = minimizedWindows().length + end.length;
    return dockSize(leftCount, rightCount, props.area.width - 16);
  };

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

  // Keep the Dock panel resized and centered when minimized/unpinned items change.
  let lastWidth = initialSize.width;
  let lastHeight = initialSize.height;
  effect(() => {
    const s = currentSize();
    if (s.width === lastWidth && s.height === lastHeight) return;
    lastWidth = s.width;
    lastHeight = s.height;
    Window.get("dock")?.setBounds({
      origin: {
        x: props.area.x + Math.round((props.area.width - s.width) / 2),
        y: props.area.y + props.area.height - s.height - d.marginBottom,
      },
      size: s,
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
        style={{ width: d.icon, alignItems: "center" }}
      >
        <View
          style={{
            opacity: pending() ? 0.55 : 1,
            borderRadius: 14,
            backgroundColor: isHovered() ? "#FFFFFF1C" : "transparent",
          }}
        >
          <Image src={appIcon(item.icon, item.label)} style={{ width: d.icon, height: d.icon }} />
        </View>
        <View style={{ height: d.dotRow, justifyContent: "center" }}>
          <View
            style={{
              width: d.dot,
              height: d.dot,
              borderRadius: d.dot / 2,
              backgroundColor: running() ? d.dotColor : "transparent",
            }}
          />
        </View>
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
        style={{ width: d.icon, alignItems: "center" }}
      >
        <View
          style={{
            borderRadius: 14,
            backgroundColor: isHovered() ? "#FFFFFF1C" : "transparent",
          }}
        >
          <Image src={iconForWindow(win(), props.items)} style={{ width: d.icon, height: d.icon }} />
        </View>
        <View style={{ height: d.dotRow, justifyContent: "center" }}>
          <View
            style={{
              width: d.dot,
              height: d.dot,
              borderRadius: d.dot / 2,
              backgroundColor: d.dotColor,
            }}
          />
        </View>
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
              borderColor: isHovered() ? "#FFFFFF66" : "#FFFFFF33",
              backgroundColor: isHovered() ? "#2A2F3BF5" : "#1E222CEB",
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
                backgroundColor: "#2C313E",
                borderBottomWidth: 1,
                borderColor: "#FFFFFF18",
              }}
            >
              <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: "#FF5F57" }} />
              <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: "#FEBC2E" }} />
              <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: "#28C840" }} />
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
                <View style={{ width: 28, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF2A" }} />
                <View style={{ width: 20, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF18" }} />
              </View>
              <View style={{ alignItems: "flex-end" }}>
                <Image
                  src={iconForWindow(win(), props.items)}
                  style={{ width: 20, height: 20, borderRadius: 5 }}
                />
              </View>
            </View>
          </View>
        </View>
        <View style={{ height: d.dotRow }} />
      </View>
    );
  };

  const showSeparator = () =>
    apps.length + unpinnedRunning().length > 0 && minimizedWindows().length + end.length > 0;

  const tooltipWidth = () => {
    const h = hovered();
    return h ? Math.max(64, h.label.length * 9 + 24) : 64;
  };
  const tooltipLeft = () => {
    const h = hovered();
    if (!h) return 0;
    const dockW = currentSize().width;
    const tipW = tooltipWidth();
    const cx = itemCenterX[h.key] ?? dockW / 2;
    return Math.max(4, Math.min(dockW - tipW - 4, Math.round(cx - tipW / 2)));
  };

  return (
    <Window
      id="dock"
      kind="panel"
      frame="none"
      defaultPosition={{
        x: props.area.x + Math.round((props.area.width - initialSize.width) / 2),
        y: props.area.y + props.area.height - initialSize.height - d.marginBottom,
      }}
      defaultSize={initialSize}
      transparent
      focusable={false}
      movable={false}
      resizable={false}
      taskbar={false}
      closable={false}
    >
      <View style={{ flex: 1 }}>
        {/* Hover tooltip row above the frosted Dock pill */}
        <View style={{ height: d.headroom, justifyContent: "flex-end", paddingBottom: 6 }}>
          <If when={hovered() !== null}>
            <View
              style={{
                marginLeft: tooltipLeft(),
                width: tooltipWidth(),
                height: 26,
                borderRadius: 7,
                alignItems: "center",
                justifyContent: "center",
                backgroundColor: "#14161CEB",
                borderWidth: 1,
                borderColor: "#FFFFFF28",
              }}
            >
              <Text style={{ fontSize: 13, color: "#FFFFFF" }}>{hovered()?.label ?? ""}</Text>
            </View>
          </If>
        </View>
        <View
          style={{
            flex: 1,
            flexDirection: "row",
            alignItems: "flex-end",
            gap: d.gap,
            paddingHorizontal: d.padX,
            paddingTop: d.padY,
            paddingBottom: d.padY - 2,
            borderRadius: d.radius,
            borderWidth: 1,
            borderColor:
              prefs().dockStyle === "light" || (prefs().dockStyle === "auto" && prefs().theme === "apple-light")
                ? "#00000020"
                : d.border,
            backgroundColor:
              prefs().dockStyle === "light" || (prefs().dockStyle === "auto" && prefs().theme === "apple-light")
                ? "#F2F4F8DC"
                : prefs().dockStyle === "auto" && prefs().theme === "midnight-ocean"
                  ? "#101E36CC"
                  : prefs().dockStyle === "auto" && prefs().theme === "emerald-noir"
                    ? "#0E201BCC"
                    : d.background,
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
                backgroundColor:
                  prefs().dockStyle === "light" || (prefs().dockStyle === "auto" && prefs().theme === "apple-light")
                    ? "#00000026"
                    : d.separator,
              }}
            />
          </If>
          <Each of={minimizedWindows()}>{(win) => minimizedTile(win)}</Each>
          <Each of={end}>{(item) => pinnedIcon(item())}</Each>
        </View>
      </View>
    </Window>
  );
}
