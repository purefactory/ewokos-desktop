// The menu bar: a transparent panel along the top of the display, the
// Apple menu, the front app's name and its menus on the left, status
// glyphs and the clock on the right. It never takes the focus, so the
// front app stays the one its menus act on.

import { cleanup, effect, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import type { DockItem } from "./config";
import { GLYPHS, GLYPHS_DARK, GLYPHS_GREEN } from "./icons";
import { type MenuItem, type MenuSpec, menuSize, MenuWindow } from "./Menu";
import {
  imeState,
  initImeClient,
  selectImeSource,
  setImeFullWidthPunct,
} from "./shared/ime";
import { desktopFps, display, type Rect, prefs, setWindowBackdrop, type WinInfo, windows, wm } from "./system";
import { resolveMenuBarTheme, theme } from "./theme";

const b = theme.menuBar;
export const SHELL_APP_ID = "desktop";
export function isShellAppId(id: string): boolean {
  return id === SHELL_APP_ID || id === "com.ewokos.desktop" || id === "com.ewokos.desktop-mobile";
}

/** The focused window of another app (the shell's own are never listed focused). */
export function frontWindow(list: WinInfo[]): WinInfo | null {
  for (let i = list.length - 1; i >= 0; i--) if (list[i].focused && !isShellAppId(list[i].app)) return list[i];
  return null;
}

const DAYS = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
const two = (n: number) => String(n).padStart(2, "0");
const clockText = (d: Date) =>
  `${DAYS[d.getDay()]} ${d.getDate()} ${MONTHS[d.getMonth()]}  ${two(d.getHours())}:${two(d.getMinutes())}`;

function useClock() {
  const now = signal(clockText(new Date()));
  const timer = setInterval(() => {
    const text = clockText(new Date());
    if (text !== now()) now.set(text);
  }, 1000);
  cleanup(() => clearInterval(timer));
  return now;
}

function useDesktopFps() {
  const fps = signal(0);
  let stopped = false;
  let busy = false;
  const poll = () => {
    if (stopped || busy) return;
    busy = true;
    desktopFps().then(
      (n) => {
        busy = false;
        if (!stopped && n !== fps()) fps.set(n);
      },
      () => {
        busy = false;
      },
    );
  };
  poll();
  const timer = setInterval(poll, 500);
  cleanup(() => {
    stopped = true;
    clearInterval(timer);
  });
  return fps;
}

export function MenuBar(props: {
  area: Rect;
  dock: DockItem[];
  onLaunch: (item: DockItem) => void;
  onAbout: () => void;
  controlCenterOpen?: () => boolean;
  onToggleControlCenter?: () => void;
  keyboardOpen?: () => boolean;
  onToggleKeyboard?: () => void;
}) {
  initImeClient();
  const clock = useClock();
  const fps = useDesktopFps();
  const opened = signal<string | null>(null);
  const hoveredId = signal<string | null>(null);
  // A press on the open menu's own title dismisses it first; that press
  // must not open it again.
  let dismissed: { id: string; at: number } | null = null;
  const titleX: Record<string, number> = {};

  const front = () => frontWindow(windows());
  const appName = () => {
    const w = front();
    if (w === null) return "EwokOS";
    const item = props.dock.find((i) => i.appId === w.app && (i.title === undefined || i.title === w.title));
    return item?.label ?? w.title ?? w.app;
  };
  const onFront = (f: (id: number) => unknown) => () => {
    const w = front();
    if (w !== null) f(w.id);
  };
  const ofFrontApp = () => {
    const w = front();
    return w === null ? [] : windows().filter((x) => x.app === w.app);
  };
  const settingsItem = props.dock.find((i) => i.id === "settings");
  const taskmgr = props.dock.find((i) => i.id === "taskmgr");
  const finder = props.dock.find((i) => i.id === "finder");

  const barColors = () => resolveMenuBarTheme(prefs());

  const syncBackdrop = () => {
    const c = barColors();
    void setWindowBackdrop("menubar", {
      style: c.backdropStyle,
      radius: c.backdropRadius,
      tint: c.backdropTint,
      cornerRadius: 0,
    });
  };
  effect(() => {
    syncBackdrop();
  });
  const initTimer = setTimeout(syncBackdrop, 30);
  cleanup(() => clearTimeout(initTimer));

  const menus: MenuSpec[] = [
    {
      id: "system",
      label: null,
      items: () => [
        { label: "About EwokOS", onSelect: props.onAbout },
        { type: "separator" },
        {
          label: "System Settings…",
          disabled: !settingsItem,
          onSelect: () => settingsItem && props.onLaunch(settingsItem),
        },
        { label: "Task Manager…", disabled: !taskmgr, onSelect: () => taskmgr && props.onLaunch(taskmgr) },
        { type: "separator" },
        { label: "Force Quit", disabled: front() === null, onSelect: onFront(wm.close) },
      ],
    },
    {
      id: "app",
      label: null,
      bold: true,
      items: () => [
        {
          label: `Hide ${appName()}`,
          shortcut: "⌘H",
          disabled: front() === null,
          onSelect: () => ofFrontApp().filter((w) => w.state !== "minimized").forEach((w) => wm.minimize(w.id)),
        },
        { type: "separator" },
        { label: `Quit ${appName()}`, shortcut: "⌘Q", disabled: front() === null, onSelect: () => ofFrontApp().forEach((w) => wm.close(w.id)) },
      ],
    },
    {
      id: "file",
      label: "File",
      items: () => [
        { label: "New Finder Window", shortcut: "⌘N", disabled: !finder, onSelect: () => finder && props.onLaunch(finder) },
        { type: "separator" },
        { label: "Close Window", shortcut: "⌘W", disabled: front() === null, onSelect: onFront(wm.close) },
      ],
    },
    {
      id: "edit",
      label: "Edit",
      items: () => [
        { label: "Undo", shortcut: "⌘Z", disabled: true },
        { label: "Redo", shortcut: "⇧⌘Z", disabled: true },
        { type: "separator" },
        { label: "Cut", shortcut: "⌘X", disabled: true },
        { label: "Copy", shortcut: "⌘C", disabled: true },
        { label: "Paste", shortcut: "⌘V", disabled: true },
        { label: "Select All", shortcut: "⌘A", disabled: true },
      ],
    },
    {
      id: "view",
      label: "View",
      items: () => [
        {
          label: front()?.state === "maximized" ? "Exit Full Size" : "Enter Full Size",
          disabled: front() === null,
          onSelect: onFront((id) => (front()?.state === "maximized" ? wm.restore(id) : wm.maximize(id))),
        },
      ],
    },
    {
      id: "window",
      label: "Window",
      items: () => {
        const others = windows().filter((w) => !isShellAppId(w.app));
        const list: MenuItem[] = others.map((w) => {
          const name = w.title || w.app;
          return {
            label: w.state === "minimized" ? `◇ ${name}` : name,
            checked: w.focused,
            onSelect: () => (w.state === "minimized" ? wm.restore(w.id) : wm.activate(w.id)),
          };
        });
        return [
          { label: "Minimize", shortcut: "⌘M", disabled: front() === null, onSelect: onFront(wm.minimize) },
          {
            label: front()?.state === "maximized" ? "Restore Size" : "Zoom",
            disabled: front() === null,
            onSelect: onFront((id) => (front()?.state === "maximized" ? wm.restore(id) : wm.maximize(id))),
          },
          ...(list.length > 0 ? [{ type: "separator" } as const, ...list] : []),
        ];
      },
    },
    {
      id: "help",
      label: "Help",
      items: () => [
        { label: "About EwokOS", onSelect: props.onAbout },
        { type: "separator" },
        { label: "EwokOS Help", disabled: true },
      ],
    },
  ];

  const inputSourceMenuSpec: MenuSpec = {
    id: "input-source",
    label: null,
    items: () => {
      const st = imeState();
      const sourceItems: MenuItem[] = st.sources.map((src) => ({
        label: src.name,
        shortcut: src.shortLabel,
        checked: src.id === st.activeId,
        onSelect: () => selectImeSource(src.id),
      }));
      const hasChinese = st.sources.some((s) => s.id.startsWith("zh-"));
      return [
        ...sourceItems,
        { type: "separator" },
        ...(hasChinese
          ? [
              {
                label: "Chinese Punctuation (，。)",
                checked: st.fullWidthPunct,
                onSelect: () => setImeFullWidthPunct(!st.fullWidthPunct),
              } as MenuItem,
            ]
          : []),
        {
          label: props.keyboardOpen?.() ? "Hide Virtual Keyboard" : "Show Virtual Keyboard",
          onSelect: () => props.onToggleKeyboard?.(),
        },
        {
          label: "Keyboard Settings…",
          disabled: !settingsItem,
          onSelect: () => settingsItem && props.onLaunch(settingsItem),
        },
      ];
    },
  };

  const toggle = (id: string) => {
    if (dismissed?.id === id && Date.now() - dismissed.at < 400) {
      dismissed = null;
      return;
    }
    dismissed = null;
    opened.set(opened() === id ? null : id);
  };
  const hoverSwitch = (id: string) => {
    if (opened() !== null && opened() !== id) {
      dismissed = null;
      opened.set(id);
    }
  };
  const close = (id: string, byDismiss = true) => {
    if (opened() !== id) return;
    dismissed = byDismiss ? { id, at: Date.now() } : null;
    opened.set(null);
  };
  const liveArea = (): Rect => display()?.safe ?? props.area;
  let lastBarX = props.area.x;
  let lastBarY = props.area.y;
  let lastBarW = props.area.width;
  effect(() => {
    const a = liveArea();
    if (a.x === lastBarX && a.y === lastBarY && a.width === lastBarW) return;
    lastBarX = a.x;
    lastBarY = a.y;
    lastBarW = a.width;
    Window.get("menubar")?.setBounds({
      origin: { x: a.x, y: a.y },
      size: { width: a.width, height: b.height },
    });
  });

  const popupPos = (spec: MenuSpec) => {
    const a = liveArea();
    const rawX = a.x + (titleX[spec.id] ?? 0);
    const { width } = menuSize(spec.items());
    const maxX = Math.max(a.x + 6, a.x + a.width - width - 6);
    return { x: Math.min(rawX, maxX), y: a.y + b.height };
  };

  const inputSourcePopupPos = () => {
    const a = liveArea();
    const { width } = menuSize(inputSourceMenuSpec.items());
    const measured = titleX["input-source"] ?? 0;
    const rawX = measured > a.width / 2 ? a.x + measured - width + 32 : a.x + a.width - width - 165;
    const maxX = Math.max(a.x + 6, a.x + a.width - width - 6);
    return { x: Math.max(a.x + 6, Math.min(rawX, maxX)), y: a.y + b.height };
  };

  const title = (spec: MenuSpec) => (
    <View
      onLayout={(e: { bounds: { origin: { x: number } } }) => (titleX[spec.id] = e.bounds.origin.x)}
      onPressDown={() => toggle(spec.id)}
      onMouseEnter={() => {
        hoveredId.set(spec.id);
        hoverSwitch(spec.id);
      }}
      onMouseLeave={() => {
        if (hoveredId() === spec.id) hoveredId.set(null);
      }}
      role="menu"
      accessibilityLabel={spec.label ?? (spec.id === "system" ? "EwokOS" : appName())}
      style={{
        // A pointer pushed against the top edge must still hit the menu.
        alignSelf: "stretch",
        paddingVertical: 4,
        flexDirection: "row",
        alignItems: "center",
      }}
    >
      <View
        style={{
          alignSelf: "stretch",
          paddingHorizontal: b.titlePadX,
          borderRadius: b.titleRadius,
          flexDirection: "row",
          alignItems: "center",
          backgroundColor:
            opened() === spec.id
              ? barColors().titleOpen
              : hoveredId() === spec.id
                ? barColors().titleHover
                : "transparent",
        }}
      >
        {spec.id === "system" ? (
          <Image
            src={barColors().isPixel ? GLYPHS_GREEN.ewok : barColors().isLight ? GLYPHS_DARK.ewok : GLYPHS.ewok}
            style={{ width: b.glyph, height: b.glyph }}
          />
        ) : (
          <Text style={{ fontSize: b.fontSize, fontWeight: spec.bold ? "bold" : "normal", color: barColors().text }}>
            {spec.id === "app" ? appName() : spec.label}
          </Text>
        )}
      </View>
    </View>
  );

  return (
    <>
      <Window
        id="menubar"
        kind="panel"
        frame="none"
        defaultPosition={{ x: props.area.x, y: props.area.y }}
        defaultSize={{ width: props.area.width, height: b.height }}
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
            flexDirection: "row",
            alignItems: "center",
            paddingHorizontal: b.padX - b.titlePadX,
            gap: b.gap,
            backgroundColor: barColors().bg,
          }}
        >
          <Each of={menus}>{(spec) => title(spec())}</Each>
          <View style={{ flex: 1 }} />
          <View style={{ flexDirection: "row", alignItems: "center", gap: 14, paddingRight: b.titlePadX }}>
            <Text style={{ fontSize: b.fontSize, color: barColors().text }}>{`${fps()} fps`}</Text>
            <Image
              src={barColors().isPixel ? GLYPHS_GREEN.battery : barColors().isLight ? GLYPHS_DARK.battery : GLYPHS.battery}
              style={{ width: b.glyph + 6, height: b.glyph + 6 }}
            />
            <Image
              src={barColors().isPixel ? GLYPHS_GREEN.wifi : barColors().isLight ? GLYPHS_DARK.wifi : GLYPHS.wifi}
              style={{ width: b.glyph, height: b.glyph }}
            />
            <Image
              src={barColors().isPixel ? GLYPHS_GREEN.search : barColors().isLight ? GLYPHS_DARK.search : GLYPHS.search}
              style={{ width: b.glyph, height: b.glyph }}
            />
            <View
              accessible={true}
              role="button"
              accessibilityLabel="Input Source Menu"
              onLayout={(e: { bounds: { origin: { x: number } } }) =>
                (titleX["input-source"] = e.bounds.origin.x)
              }
              onPressDown={() => toggle("input-source")}
              onMouseEnter={() => {
                hoveredId.set("input-source");
                hoverSwitch("input-source");
              }}
              onMouseLeave={() => {
                if (hoveredId() === "input-source") hoveredId.set(null);
              }}
              style={{
                paddingHorizontal: 6,
                paddingVertical: 3,
                borderRadius: b.titleRadius,
                backgroundColor:
                  opened() === "input-source"
                    ? barColors().titleOpen
                    : hoveredId() === "input-source"
                      ? barColors().titleHover
                      : "transparent",
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: b.fontSize, fontWeight: "600", color: barColors().text }}>
                {imeState().active.shortLabel}
              </Text>
            </View>
            <View
              accessible={true}
              role="button"
              accessibilityLabel="Control Center"
              onPressDown={() => {
                opened.set(null);
                props.onToggleControlCenter?.();
              }}
              onMouseEnter={() => hoveredId.set("control-center")}
              onMouseLeave={() => {
                if (hoveredId() === "control-center") hoveredId.set(null);
              }}
              style={{
                paddingHorizontal: 6,
                paddingVertical: 3,
                borderRadius: b.titleRadius,
                backgroundColor: props.controlCenterOpen?.()
                  ? barColors().titleOpen
                  : hoveredId() === "control-center"
                    ? barColors().titleHover
                    : "transparent",
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Image
                src={barColors().isPixel ? GLYPHS_GREEN.controls : barColors().isLight ? GLYPHS_DARK.controls : GLYPHS.controls}
                style={{ width: b.glyph, height: b.glyph }}
              />
            </View>
            <Text style={{ fontSize: b.fontSize, color: barColors().text }}>{clock()}</Text>
          </View>
        </View>
      </Window>
      <Each of={menus}>
        {(spec) => (
          <If when={opened() === spec().id}>
            <MenuWindow
              spec={spec()}
              at={popupPos(spec())}
              onClose={(byDismiss) => close(spec().id, byDismiss)}
            />
          </If>
        )}
      </Each>
      <If when={opened() === "input-source"}>
        <MenuWindow
          spec={inputSourceMenuSpec}
          at={inputSourcePopupPos()}
          onClose={(byDismiss) => close("input-source", byDismiss)}
        />
      </If>
    </>
  );
}
