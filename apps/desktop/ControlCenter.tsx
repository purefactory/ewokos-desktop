// Apple macOS / iPadOS frosted-glass Control Center for `/apps/desktop`.
//
// Opens as a `kind="popup"` (`focusable={false}`) directly under the top-right
// Control Center glyph in MenuBar so opening it never steals keyboard focus
// from the active application window.

import { cleanup, effect, host, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import type { DockItem } from "./config";
import {
  display,
  mergePrefs,
  prefs,
  type Rect,
  setWindowBackdrop,
  tokens,
} from "./system";
import { resolveMenuBarTheme, theme } from "./theme";

export interface ControlCenterProps {
  open: () => boolean;
  area: () => Rect;
  dock: DockItem[];
  keyboardOpen: () => boolean;
  onToggleKeyboard: () => void;
  onLaunch: (item: DockItem) => void;
  onClose: (byDismiss?: boolean) => void;
}

const CC_WIN_ID = "control-center";

export function computeDesktopControlCenterBounds(area: Rect, anchorBottom = false) {
  const width = Math.min(336, Math.max(296, area.width - 20));
  const height = 318;
  const x = Math.max(area.x + 8, area.x + area.width - width - 12);
  const y = anchorBottom
    ? Math.max(area.y + 8, area.y + area.height - 48 - height - 10)
    : area.y + theme.menuBar.height + 6;
  return { x, y, width, height };
}

const svgIcon = (inner: string, color: string) =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="${color}" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">${inner}</svg>`,
  )}`;

const iconWifi = (c: string) =>
  svgIcon(
    `<path d="M3 8.8a13.5 13.5 0 0 1 18 0"/><path d="M6.3 12.2a8.8 8.8 0 0 1 11.4 0"/><path d="M9.6 15.6a4.2 4.2 0 0 1 4.8 0"/><circle cx="12" cy="19" r="1.3" fill="${c}" stroke="none"/>`,
    c,
  );

const iconBluetooth = (c: string) =>
  svgIcon(`<path d="m7 7 10 10-5 5V2l5 5L7 17"/>`, c);

const iconAirDrop = (c: string) =>
  svgIcon(
    `<path d="M5.6 17.5a8.5 8.5 0 1 1 12.8 0"/><path d="M8.3 15.1a5 5 0 1 1 7.4 0"/><circle cx="12" cy="12" r="1.5" fill="${c}" stroke="none"/>`,
    c,
  );

const iconKeyboard = (c: string) =>
  svgIcon(
    `<rect x="2.5" y="5.5" width="19" height="13" rx="2.4"/><path d="M6 9.5h1.5M10 9.5h1.5M14 9.5h1.5M17.5 9.5h.5M6 12.8h1.5M10 12.8h1.5M14 12.8h1.5M17.5 12.8h.5M7.5 16h9"/>`,
    c,
  );

const iconAppearance = (c: string) =>
  svgIcon(
    `<circle cx="12" cy="12" r="8"/><path d="M12 4a8 8 0 0 1 0 16z" fill="${c}" stroke="none"/>`,
    c,
  );

const iconSun = (c: string) =>
  svgIcon(
    `<circle cx="12" cy="12" r="4" fill="${c}" stroke="none"/><path d="M12 2.5v2.2M12 19.3v2.2M4.9 4.9l1.6 1.6M17.5 17.5l1.6 1.6M2.5 12h2.2M19.3 12h2.2M4.9 19.1l1.6-1.6M17.5 6.5l1.6-1.6"/>`,
    c,
  );

const iconVolume = (c: string) =>
  svgIcon(
    `<path d="M11 5 6 9H3v6h3l5 4z" fill="${c}" stroke="none"/><path d="M15.5 8.5a5 5 0 0 1 0 7"/><path d="M18.6 6a8.8 8.8 0 0 1 0 12"/>`,
    c,
  );

const iconSettings = (c: string) =>
  svgIcon(
    `<circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.6 1.6 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.6 1.6 0 0 0-1.8-.3 1.6 1.6 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.6 1.6 0 0 0-1-1.5 1.6 1.6 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.6 1.6 0 0 0 .3-1.8 1.6 1.6 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.6 1.6 0 0 0 1.5-1 1.6 1.6 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.6 1.6 0 0 0 1.8.3h.1a1.6 1.6 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.6 1.6 0 0 0 1 1.5 1.6 1.6 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.6 1.6 0 0 0-.3 1.8v.1a1.6 1.6 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.6 1.6 0 0 0-1.5 1z"/>`,
    c,
  );

const iconActivity = (c: string) =>
  svgIcon(`<path d="M3 12h4l2.5-6 4.5 12 2.5-6H21"/>`, c);

type PointerPosEvent = {
  position?: { x?: number; y?: number };
  touches?: Array<{ position?: { x?: number; y?: number } }>;
};

function readLocalX(ev?: PointerPosEvent): number | null {
  if (ev?.position && typeof ev.position.x === "number") return ev.position.x;
  const t0 = ev?.touches?.[0];
  if (t0?.position && typeof t0.position.x === "number") return t0.position.x;
  return null;
}

export function ControlCenter(props: ControlCenterProps) {
  const wifiOn = signal(true);
  const btOn = signal(false);
  const airDropOn = signal(true);
  const netLabel = signal("Checking…");
  const btLabel = signal("Checking…");
  const btAvail = signal(false);
  const brightness = signal(0.8);
  const volume = signal(0.72);
  let activeSlider: "brightness" | "volume" | null = null;

  const refreshLiveConn = () => {
    void (async () => {
      const [w, n, b] = await Promise.all([
        host.call<{ available?: boolean; connected?: boolean; ssid?: string }>("ewok.wifi.state", {}).catch(() => null),
        host.call<{ connected?: boolean; ip?: string; kind?: string }>("ewok.net.info", {}).catch(() => null),
        host.call<{ available?: boolean; powered?: boolean }>("ewok.bt.state", {}).catch(() => null),
      ]);
      if (w?.available) {
        wifiOn.set(Boolean(w.connected));
        netLabel.set(w.connected && w.ssid ? w.ssid : "Not Connected");
      } else if (n?.connected) {
        wifiOn.set(true);
        netLabel.set(n.ip ? `LAN ${n.ip}` : "Ethernet");
      } else {
        wifiOn.set(false);
        netLabel.set("Offline");
      }
      if (b?.available) {
        btAvail.set(true);
        btOn.set(Boolean(b.powered));
        btLabel.set(b.powered ? "On" : "Off");
      } else {
        btAvail.set(false);
        btOn.set(false);
        btLabel.set("Unavailable");
      }
    })();
  };

  const isLight = () => tokens()["--is-light"];
  const isPixel = () => tokens()["--is-pixel"];
  const isFluent = () => tokens()["--ui-style"] === "fluent";
  const anchorBottom = () => !resolveMenuBarTheme(prefs()).visible;

  const bounds = () => {
    const a = display()?.safe ?? props.area();
    return computeDesktopControlCenterBounds(a, anchorBottom());
  };

  let lastKey = "";
  let ccTimer: ReturnType<typeof setTimeout> | null = null;
  const syncCcWindow = () => {
    if (!props.open()) return;
    const b = bounds();
    const k = `${b.x},${b.y},${b.width},${b.height}`;
    if (k !== lastKey) {
      lastKey = k;
      Window.get(CC_WIN_ID)?.setBounds({
        origin: { x: b.x, y: b.y },
        size: { width: b.width, height: b.height },
      });
    }
    void setWindowBackdrop(CC_WIN_ID, {
      style: isPixel() ? "none" : "acrylic",
      radius: 22,
      tint: isLight() ? 0x38eef2f8 : isFluent() ? 0x521e1e1e : 0x481a1e28,
      cornerRadius: isFluent() ? 8 : 20,
    });
  };
  effect(() => {
    if (!props.open()) {
      lastKey = "";
      if (ccTimer) {
        clearTimeout(ccTimer);
        ccTimer = null;
      }
      return;
    }
    syncCcWindow();
    refreshLiveConn();
    if (ccTimer) clearTimeout(ccTimer);
    ccTimer = setTimeout(() => {
      ccTimer = null;
      lastKey = "";
      syncCcWindow();
    }, 24);
  });
  cleanup(() => {
    if (ccTimer) clearTimeout(ccTimer);
  });

  const panelBg = () =>
    isPixel()
      ? "rgba(2, 16, 6, 0.94)"
      : isLight()
        ? "rgba(240, 244, 250, 0.88)"
        : isFluent()
          ? "rgba(32, 32, 32, 0.95)"
          : "rgba(30, 34, 44, 0.86)";
  const panelBorder = () =>
    isPixel()
      ? "rgba(0, 255, 65, 0.40)"
      : isLight()
        ? "rgba(15, 23, 42, 0.12)"
        : "rgba(255, 255, 255, 0.16)";
  const cardBg = () =>
    isPixel()
      ? "rgba(6, 36, 14, 0.90)"
      : isLight()
        ? "rgba(255, 255, 255, 0.78)"
        : "rgba(255, 255, 255, 0.11)";
  const circleOffBg = () =>
    isPixel()
      ? "rgba(0, 255, 65, 0.14)"
      : isLight()
        ? "rgba(15, 23, 42, 0.10)"
        : "rgba(255, 255, 255, 0.16)";
  const fg = () => (isPixel() ? "#00FF41" : isLight() ? "#0F172A" : "#FFFFFF");
  const muted = () =>
    isPixel()
      ? "rgba(0, 255, 65, 0.62)"
      : isLight()
        ? "rgba(15, 23, 42, 0.56)"
        : "rgba(255, 255, 255, 0.60)";
  const accentBlue = () => (isPixel() ? "#00FF41" : "#0A84FF");
  const sliderTrack = () =>
    isPixel()
      ? "rgba(4, 28, 10, 0.94)"
      : isLight()
        ? "rgba(15, 23, 42, 0.12)"
        : "rgba(255, 255, 255, 0.16)";

  const toggleAppearance = () => {
    const nextTheme = isLight() ? "macos-dark" : "apple-light";
    const nextScheme: "dark" | "light" = isLight() ? "dark" : "light";
    mergePrefs({ theme: nextTheme });
    void host
      .call("ewok.settings.broadcast", { theme: nextTheme, colorScheme: nextScheme })
      .catch(() => {});
  };

  const settingsItem = () =>
    props.dock.find(
      (i) => i.id === "settings" || i.id === "com.ewokos.settings" || i.icon === "settings",
    );
  const taskmgrItem = () =>
    props.dock.find(
      (i) =>
        i.id === "taskmgr" ||
        i.id === "com.ewokos.taskmgr" ||
        i.icon === "activity" ||
        i.icon === "taskmgr",
    );

  const SLIDER_W = 280;
  const updateSlider = (which: "brightness" | "volume", ev?: PointerPosEvent) => {
    const lx = readLocalX(ev);
    if (lx === null) return;
    const ratio = Math.max(0.05, Math.min(1, lx / SLIDER_W));
    if (which === "brightness") brightness.set(ratio);
    else volume.set(ratio);
  };

  const connRow = (
    label: string,
    sub: () => string,
    active: () => boolean,
    icon: (c: string) => string,
    onPress: () => void,
  ) => (
    <View
      accessible={true}
      role="button"
      accessibilityLabel={label}
      style={{
        flexDirection: "row",
        alignItems: "center",
        gap: 9,
        paddingVertical: 2,
      }}
      onPress={onPress}
    >
      <View
        style={{
          width: 30,
          height: 30,
          borderRadius: 15,
          backgroundColor: active() ? accentBlue() : circleOffBg(),
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <Image
          src={icon(active() ? (isPixel() ? "#021006" : "#FFFFFF") : fg())}
          style={{ width: 15, height: 15 }}
        />
      </View>
      <View style={{ flex: 1, minWidth: 0 }}>
        <Text numberOfLines={1} style={{ fontSize: 12, fontWeight: "600", color: fg() }}>
          {label}
        </Text>
        <Text numberOfLines={1} style={{ fontSize: 10, color: muted() }}>
          {sub()}
        </Text>
      </View>
    </View>
  );

  const fluentTile = (
    label: string,
    active: () => boolean,
    icon: (c: string) => string,
    onPress: () => void,
  ) => (
    <View
      accessible={true}
      role="button"
      accessibilityLabel={label}
      style={{
        flex: 1,
        flexDirection: "column",
        alignItems: "center",
        gap: 6,
      }}
      onPress={onPress}
    >
      <View
        hoverStyle={{ backgroundColor: active() ? accentBlue() : "#FFFFFF1C" }}
        style={{
          width: "100%",
          height: 44,
          borderRadius: 4,
          borderWidth: 1,
          borderColor: active() ? accentBlue() : "#FFFFFF16",
          backgroundColor: active() ? accentBlue() : "#FFFFFF10",
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <Image
          src={icon(active() ? "#000000" : fg())}
          style={{ width: 17, height: 17 }}
        />
      </View>
      <Text numberOfLines={1} style={{ fontSize: 11, color: fg(), textAlign: "center" }}>
        {label}
      </Text>
    </View>
  );

  return (
    <Window
      id={CC_WIN_ID}
      open={props.open()}
      kind="popup"
      frame="none"
      defaultPosition={{ x: bounds().x, y: bounds().y }}
      defaultSize={{ width: bounds().width, height: bounds().height }}
      transparent
      focusable={false}
      movable={false}
      resizable={false}
      taskbar={false}
      closable={false}
      onOpenChange={({ open }: { open: boolean }) => {
        if (!open) props.onClose(true);
      }}
    >
      <If when={props.open() && isFluent()}>
        {/* Authentic Windows 11 Quick Settings Flyout */}
        <View
          accessible={true}
          accessibilityLabel="Quick Settings"
          style={{
            width: bounds().width,
            height: bounds().height,
            borderRadius: 8,
            backgroundColor: panelBg(),
            borderWidth: 1,
            borderColor: panelBorder(),
            overflow: "hidden",
            flexDirection: "column",
            justifyContent: "space-between",
          }}
          onMouseUp={() => {
            activeSlider = null;
          }}
        >
          <View style={{ flex: 1, padding: 14, gap: 12, flexDirection: "column" }}>
            {/* Row 1: 3 Fluent Quick Toggle Tiles */}
            <View style={{ flexDirection: "row", gap: 8 }}>
              {fluentTile("Network", wifiOn, iconWifi, () => refreshLiveConn())}
              {fluentTile("Bluetooth", btOn, iconBluetooth, () => {
                if (btAvail()) {
                  const next = !btOn();
                  void host
                    .call("ewok.bt.cmd", { op: next ? "open" : "close" })
                    .finally(() => refreshLiveConn());
                } else {
                  refreshLiveConn();
                }
              })}
              {fluentTile("Nearby sharing", airDropOn, iconAirDrop, () =>
                airDropOn.set(!airDropOn()),
              )}
            </View>

            {/* Row 2: 3 Fluent Quick Toggle Tiles */}
            <View style={{ flexDirection: "row", gap: 8 }}>
              {fluentTile("Touch keyboard", props.keyboardOpen, iconKeyboard, () => {
                const willOpen = !props.keyboardOpen();
                props.onToggleKeyboard();
                if (willOpen) props.onClose(false);
              })}
              {fluentTile(isLight() ? "Light mode" : "Dark mode", () => !isLight(), iconAppearance, toggleAppearance)}
              {fluentTile("Task Manager", () => false, iconActivity, () => {
                props.onClose(false);
                const item = taskmgrItem();
                if (item) props.onLaunch(item);
              })}
            </View>

            {/* Windows 11 Horizontal Brightness Slider */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: 10, paddingTop: 2 }}>
              <Image src={iconSun(fg())} style={{ width: 16, height: 16 }} />
              <View
                accessible={true}
                role="slider"
                accessibilityLabel="Display Brightness"
                style={{
                  flex: 1,
                  height: 20,
                  justifyContent: "center",
                }}
                onPressDown={(ev?: PointerPosEvent) => {
                  activeSlider = "brightness";
                  updateSlider("brightness", ev);
                }}
                onMouseMove={(ev?: PointerPosEvent) => {
                  if (activeSlider === "brightness") updateSlider("brightness", ev);
                }}
                onPressUp={() => {
                  activeSlider = null;
                }}
              >
                <View style={{ height: 4, borderRadius: 2, backgroundColor: "#FFFFFF24", overflow: "hidden" }}>
                  <View
                    style={{
                      width: `${Math.round(brightness() * 100)}%`,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: accentBlue(),
                    }}
                  />
                </View>
              </View>
            </View>

            {/* Windows 11 Horizontal Volume Slider */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
              <Image src={iconVolume(fg())} style={{ width: 16, height: 16 }} />
              <View
                accessible={true}
                role="slider"
                accessibilityLabel="System Volume"
                style={{
                  flex: 1,
                  height: 20,
                  justifyContent: "center",
                }}
                onPressDown={(ev?: PointerPosEvent) => {
                  activeSlider = "volume";
                  updateSlider("volume", ev);
                }}
                onMouseMove={(ev?: PointerPosEvent) => {
                  if (activeSlider === "volume") updateSlider("volume", ev);
                }}
                onPressUp={() => {
                  activeSlider = null;
                }}
              >
                <View style={{ height: 4, borderRadius: 2, backgroundColor: "#FFFFFF24", overflow: "hidden" }}>
                  <View
                    style={{
                      width: `${Math.round(volume() * 100)}%`,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: accentBlue(),
                    }}
                  />
                </View>
              </View>
            </View>
          </View>

          {/* Windows 11 Quick Settings Footer Bar */}
          <View
            style={{
              height: 42,
              backgroundColor: isLight() ? "#E8E8E8F5" : "#191919F5",
              borderTopWidth: 1,
              borderColor: panelBorder(),
              paddingHorizontal: 14,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            <Text style={{ fontSize: 12, color: fg() }}>100%  ·  {netLabel()}</Text>
            <View
              accessible={true}
              role="button"
              accessibilityLabel="All settings"
              hoverStyle={{ backgroundColor: "#FFFFFF14" }}
              style={{
                width: 32,
                height: 32,
                borderRadius: 4,
                alignItems: "center",
                justifyContent: "center",
              }}
              onPress={() => {
                props.onClose(false);
                const item = settingsItem();
                if (item) props.onLaunch(item);
              }}
            >
              <Image src={iconSettings(fg())} style={{ width: 15, height: 15 }} />
            </View>
          </View>
        </View>
      </If>
      <If when={props.open() && !isFluent()}>
        <View
          accessible={true}
          accessibilityLabel="Control Center"
          style={{
            width: bounds().width,
            height: bounds().height,
            borderRadius: isFluent() ? 8 : 20,
            backgroundColor: panelBg(),
            borderWidth: 1,
            borderColor: panelBorder(),
            padding: 12,
            gap: 10,
            flexDirection: "column",
          }}
          onMouseUp={() => {
            activeSlider = null;
          }}
        >
          {/* Row 1: Connectivity Stack (Left) + Virtual Keyboard & Appearance Toggles (Right) */}
          <View style={{ flexDirection: "row", gap: 10, height: 132 }}>
            <View
              style={{
                flex: 1,
                borderRadius: 15,
                backgroundColor: cardBg(),
                paddingHorizontal: 10,
                paddingVertical: 10,
                justifyContent: "space-between",
              }}
            >
              {connRow("Network", () => netLabel(), wifiOn, iconWifi, () => refreshLiveConn())}
              {connRow("Bluetooth", () => btLabel(), btOn, iconBluetooth, () => {
                if (btAvail()) {
                  const next = !btOn();
                  void host
                    .call("ewok.bt.cmd", { op: next ? "open" : "close" })
                    .finally(() => refreshLiveConn());
                } else {
                  refreshLiveConn();
                }
              })}
              {connRow(
                "AirDrop",
                () => (airDropOn() ? "Contacts Only" : "Off"),
                airDropOn,
                iconAirDrop,
                () => airDropOn.set(!airDropOn()),
              )}
            </View>

            <View style={{ flex: 1, gap: 10, justifyContent: "space-between" }}>
              {/* Virtual Keyboard Open/Close Toggle Tile */}
              <View
                accessible={true}
                role="button"
                accessibilityLabel="Virtual Keyboard"
                style={{
                  flex: 1,
                  borderRadius: 15,
                  backgroundColor: props.keyboardOpen()
                    ? isPixel()
                      ? "#00FF41"
                      : "rgba(255, 255, 255, 0.94)"
                    : cardBg(),
                  paddingHorizontal: 11,
                  flexDirection: "row",
                  alignItems: "center",
                  gap: 9,
                }}
                onPress={() => {
                  const willOpen = !props.keyboardOpen();
                  props.onToggleKeyboard();
                  if (willOpen) props.onClose(false);
                }}
              >
                <View
                  style={{
                    width: 32,
                    height: 32,
                    borderRadius: 16,
                    backgroundColor: props.keyboardOpen()
                      ? isPixel()
                        ? "#021006"
                        : "#0A84FF"
                      : circleOffBg(),
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Image
                    src={iconKeyboard(
                      props.keyboardOpen()
                        ? isPixel()
                          ? "#00FF41"
                          : "#FFFFFF"
                        : fg(),
                    )}
                    style={{ width: 17, height: 17 }}
                  />
                </View>
                <View style={{ flex: 1, minWidth: 0 }}>
                  <Text
                    numberOfLines={1}
                    style={{
                      fontSize: 12,
                      fontWeight: "600",
                      color: props.keyboardOpen() ? "#0F172A" : fg(),
                    }}
                  >
                    Keyboard
                  </Text>
                  <Text
                    numberOfLines={1}
                    style={{
                      fontSize: 10,
                      fontWeight: "500",
                      color: props.keyboardOpen() ? "#475569" : muted(),
                    }}
                  >
                    {props.keyboardOpen() ? "On" : "Off"}
                  </Text>
                </View>
              </View>

              {/* Appearance Dark / Light Toggle Tile */}
              <View
                accessible={true}
                role="button"
                accessibilityLabel={isLight() ? "Switch to Dark Mode" : "Switch to Light Mode"}
                style={{
                  flex: 1,
                  borderRadius: 15,
                  backgroundColor: cardBg(),
                  paddingHorizontal: 11,
                  flexDirection: "row",
                  alignItems: "center",
                  gap: 9,
                }}
                onPress={toggleAppearance}
              >
                <View
                  style={{
                    width: 32,
                    height: 32,
                    borderRadius: 16,
                    backgroundColor: isLight() ? accentBlue() : circleOffBg(),
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Image
                    src={iconAppearance(isLight() ? "#FFFFFF" : fg())}
                    style={{ width: 17, height: 17 }}
                  />
                </View>
                <View style={{ flex: 1, minWidth: 0 }}>
                  <Text numberOfLines={1} style={{ fontSize: 12, fontWeight: "600", color: fg() }}>
                    {isLight() ? "Light Mode" : "Dark Mode"}
                  </Text>
                  <Text numberOfLines={1} style={{ fontSize: 10, color: muted() }}>
                    Appearance
                  </Text>
                </View>
              </View>
            </View>
          </View>

          {/* Row 2: Display Brightness Horizontal Slider Card */}
          <View
            style={{
              borderRadius: 15,
              backgroundColor: cardBg(),
              paddingHorizontal: 12,
              paddingVertical: 9,
              gap: 6,
            }}
          >
            <Text style={{ fontSize: 11, fontWeight: "600", color: fg() }}>Display</Text>
            <View
              accessible={true}
              role="button"
              accessibilityLabel={`Brightness ${Math.round(brightness() * 100)}%`}
              style={{
                height: 22,
                borderRadius: 11,
                backgroundColor: sliderTrack(),
                overflow: "hidden",
                flexDirection: "row",
                alignItems: "center",
              }}
              onPressDown={(ev?: PointerPosEvent) => {
                activeSlider = "brightness";
                updateSlider("brightness", ev);
              }}
              onMouseMove={(ev?: PointerPosEvent) => {
                if (activeSlider === "brightness") updateSlider("brightness", ev);
              }}
              onPressUp={() => {
                activeSlider = null;
              }}
            >
              <View
                style={{
                  width: `${Math.round(brightness() * 100)}%`,
                  height: 22,
                  borderRadius: 11,
                  backgroundColor: isPixel() ? "#00FF41" : "#FFFFFF",
                }}
              />
              <View style={{ position: "absolute", left: 6 }}>
                <Image
                  src={iconSun(isPixel() ? "#021006" : "#475569")}
                  style={{ width: 13, height: 13 }}
                />
              </View>
            </View>
          </View>

          {/* Row 3: Sound Volume Slider + Quick App Buttons */}
          <View style={{ flexDirection: "row", gap: 10, flex: 1 }}>
            <View
              style={{
                flex: 1.6,
                borderRadius: 15,
                backgroundColor: cardBg(),
                paddingHorizontal: 12,
                paddingVertical: 9,
                justifyContent: "space-between",
              }}
            >
              <Text style={{ fontSize: 11, fontWeight: "600", color: fg() }}>Sound</Text>
              <View
                accessible={true}
                role="button"
                accessibilityLabel={`Volume ${Math.round(volume() * 100)}%`}
                style={{
                  height: 22,
                  borderRadius: 11,
                  backgroundColor: sliderTrack(),
                  overflow: "hidden",
                  flexDirection: "row",
                  alignItems: "center",
                }}
                onPressDown={(ev?: PointerPosEvent) => {
                  activeSlider = "volume";
                  updateSlider("volume", ev);
                }}
                onMouseMove={(ev?: PointerPosEvent) => {
                  if (activeSlider === "volume") updateSlider("volume", ev);
                }}
                onPressUp={() => {
                  activeSlider = null;
                }}
              >
                <View
                  style={{
                    width: `${Math.round(volume() * 100)}%`,
                    height: 22,
                    borderRadius: 11,
                    backgroundColor: isPixel() ? "#00FF41" : "#FFFFFF",
                  }}
                />
                <View style={{ position: "absolute", left: 6 }}>
                  <Image
                    src={iconVolume(isPixel() ? "#021006" : "#475569")}
                    style={{ width: 13, height: 13 }}
                  />
                </View>
              </View>
            </View>

            <View
              accessible={true}
              role="button"
              accessibilityLabel="Open Activity Monitor"
              style={{
                flex: 0.7,
                borderRadius: 15,
                backgroundColor: cardBg(),
                alignItems: "center",
                justifyContent: "center",
              }}
              onPress={() => {
                props.onClose(false);
                const item = taskmgrItem();
                if (item) props.onLaunch(item);
              }}
            >
              <Image src={iconActivity(fg())} style={{ width: 19, height: 19 }} />
            </View>

            <View
              accessible={true}
              role="button"
              accessibilityLabel="Open System Settings"
              style={{
                flex: 0.7,
                borderRadius: 15,
                backgroundColor: cardBg(),
                alignItems: "center",
                justifyContent: "center",
              }}
              onPress={() => {
                props.onClose(false);
                const item = settingsItem();
                if (item) props.onLaunch(item);
              }}
            >
              <Image src={iconSettings(fg())} style={{ width: 19, height: 19 }} />
            </View>
          </View>
        </View>
      </If>
    </Window>
  );
}
