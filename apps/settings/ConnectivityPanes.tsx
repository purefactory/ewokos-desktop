// Apple-style Wi-Fi, Bluetooth, and About panes for System Settings.

import { signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import {
  type DisplayInfo,
  type GpuInfo,
  type Palette,
  type SystemPrefs,
} from "./data";

function SettingsSwitch(props: { ui: Palette; on: boolean; onToggle: () => void }) {
  return (
    <Button
      onPress={props.onToggle}
      style={{
        width: 46,
        height: 26,
        borderRadius: 13,
        backgroundColor: props.on ? props.ui.accent : props.ui.control,
        padding: 3,
        justifyContent: "center",
        alignItems: props.on ? "flex-end" : "flex-start",
      }}
    >
      <View
        style={{
          width: 20,
          height: 20,
          borderRadius: 10,
          backgroundColor: props.ui.isPixel ? (props.on ? "#020A04" : "#39FF6A") : "#ffffff",
        }}
      />
    </Button>
  );
}

interface WifiNetworkEntry {
  ssid: string;
  band: string;
  security: string;
  bars: 1 | 2 | 3;
}

const WIFI_NETWORKS: readonly WifiNetworkEntry[] = [
  { ssid: "EwokNet-5G", band: "Wi-Fi 6 · 5 GHz", security: "WPA3", bars: 3 },
  { ssid: "EwokStudio-6E", band: "Wi-Fi 6E · 6 GHz", security: "WPA3", bars: 3 },
  { ssid: "Endor-Mesh", band: "Wi-Fi 6 · 5 GHz", security: "WPA2", bars: 2 },
  { ssid: "Starship-Guest", band: "2.4 GHz", security: "Open", bars: 2 },
];

function SignalBars(props: { bars: number; color: string; muted: string }) {
  return (
    <View style={{ flexDirection: "row", alignItems: "flex-end", gap: 2, height: 13 }}>
      {[5, 9, 13].map((h, i) => (
        <View
          key={i}
          style={{
            width: 3,
            height: h,
            borderRadius: 1.5,
            backgroundColor: i < props.bars ? props.color : props.muted,
          }}
        />
      ))}
    </View>
  );
}

export function WifiPane(props: {
  ui: Palette;
  p: SystemPrefs;
  compact?: boolean;
  onApply: (patch: Partial<SystemPrefs>, label: string) => void;
}) {
  const { ui, p, compact = false, onApply } = props;
  const wifiOn = p.wifiEnabled !== false;
  const activeSsid = p.wifiNetwork || "EwokNet-5G";
  const otherNetworks = WIFI_NETWORKS.filter((n) => n.ssid !== activeSsid);

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      {/* Main Wi-Fi switch + current network */}
      <View
        style={{
          backgroundColor: ui.card,
          borderRadius: 12,
          borderWidth: 1,
          borderColor: ui.hairline,
          overflow: "hidden",
        }}
      >
        <View
          style={{
            minHeight: 52,
            paddingHorizontal: compact ? 14 : 16,
            paddingVertical: 11,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
            borderBottomWidth: wifiOn ? 1 : 0,
            borderColor: ui.hairline,
            gap: 12,
          }}
        >
          <View style={{ flex: 1, minWidth: 0, gap: 2 }}>
            <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Wi-Fi</Text>
            <Text style={{ fontSize: 13, lineHeight: 18, color: ui.secondary }}>
              {wifiOn ? `Connected to ${activeSsid}` : "Wireless networking disabled"}
            </Text>
          </View>
          <SettingsSwitch
            ui={ui}
            on={wifiOn}
            onToggle={() => onApply({ wifiEnabled: !wifiOn }, wifiOn ? "Wi-Fi Off" : "Wi-Fi On")}
          />
        </View>

        {wifiOn ? (
          <View
            style={{
              minHeight: 52,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 11,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              gap: 10,
            }}
          >
            <View style={{ flexDirection: "row", alignItems: "center", gap: 10, flex: 1, minWidth: 0 }}>
              <Text style={{ fontSize: 15, fontWeight: "700", color: ui.accent }}>✓</Text>
              <View style={{ flex: 1, minWidth: 0, gap: 2 }}>
                <Text numberOfLines={1} style={{ fontSize: 15, fontWeight: "600", color: ui.text }}>
                  {activeSsid}
                </Text>
                <Text style={{ fontSize: 12, color: ui.secondary }}>
                  {WIFI_NETWORKS.find((n) => n.ssid === activeSsid)?.band ?? "Wi-Fi 6"} · Connected
                </Text>
              </View>
            </View>
            <SignalBars bars={3} color={ui.accent} muted={ui.control} />
          </View>
        ) : null}
      </View>

      {wifiOn ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
            NETWORK DETAILS
          </Text>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 12,
              borderWidth: 1,
              borderColor: ui.hairline,
              overflow: "hidden",
            }}
          >
            {[
              ["IP Address", "10.0.2.15"],
              ["Subnet Mask", "255.255.255.0"],
              ["Router", "10.0.2.2"],
              ["DNS", "10.0.2.3"],
              ["Interface", "virtio-net (/dev/net0)"],
            ].map(([label, val], idx, arr) => (
              <View
                key={label}
                style={{
                  minHeight: 44,
                  paddingHorizontal: compact ? 14 : 16,
                  paddingVertical: 10,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                  borderBottomWidth: idx < arr.length - 1 ? 1 : 0,
                  borderColor: ui.hairline,
                  gap: 12,
                }}
              >
                <Text style={{ fontSize: 14, fontWeight: "500", color: ui.text }}>{label}</Text>
                <Text style={{ fontSize: 14, color: ui.secondary }}>{val}</Text>
              </View>
            ))}
          </View>
        </View>
      ) : null}

      {wifiOn ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
            OTHER NETWORKS
          </Text>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 12,
              borderWidth: 1,
              borderColor: ui.hairline,
              overflow: "hidden",
            }}
          >
            {otherNetworks.map((net, idx) => (
              <Button
                key={net.ssid}
                onPress={() => onApply({ wifiNetwork: net.ssid, wifiEnabled: true }, `Joined ${net.ssid}`)}
                hoverStyle={{ backgroundColor: ui.rowHover }}
                style={{
                  minHeight: 50,
                  paddingHorizontal: compact ? 14 : 16,
                  paddingVertical: 10,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                  borderBottomWidth: idx < otherNetworks.length - 1 ? 1 : 0,
                  borderColor: ui.hairline,
                  backgroundColor: "transparent",
                  gap: 10,
                }}
              >
                <View style={{ flex: 1, minWidth: 0, gap: 2 }}>
                  <Text numberOfLines={1} style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>
                    {net.ssid}
                  </Text>
                  <Text style={{ fontSize: 12, color: ui.secondary }}>
                    {net.band} · {net.security}
                  </Text>
                </View>
                <SignalBars bars={net.bars} color={ui.secondary} muted={ui.control} />
              </Button>
            ))}
          </View>
        </View>
      ) : null}
    </View>
  );
}

interface BtDevice {
  id: string;
  name: string;
  kind: string;
  battery: string;
}

const BT_DEVICES: readonly BtDevice[] = [
  { id: "airpods", name: "AirPods Pro", kind: "Spatial Audio", battery: "94%" },
  { id: "keyboard", name: "Magic Keyboard", kind: "Input Device", battery: "82%" },
  { id: "trackpad", name: "Ewok Trackpad", kind: "Multi-Touch", battery: "76%" },
  { id: "gamepad", name: "DualSense Wireless", kind: "Controller", battery: "68%" },
];

const btConnected = signal<Record<string, boolean>>({
  airpods: true,
  keyboard: true,
  trackpad: false,
  gamepad: false,
});

export function BluetoothPane(props: {
  ui: Palette;
  p: SystemPrefs;
  compact?: boolean;
  onApply: (patch: Partial<SystemPrefs>, label: string) => void;
}) {
  const { ui, p, compact = false, onApply } = props;
  const btOn = p.bluetoothEnabled !== false;

  const toggleDevice = (dev: BtDevice) => {
    const cur = btConnected();
    const nextVal = !cur[dev.id];
    btConnected.set({ ...cur, [dev.id]: nextVal });
    onApply({}, nextVal ? `Connected ${dev.name}` : `Disconnected ${dev.name}`);
  };

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View style={{ flexDirection: "column", gap: 8 }}>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 12,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          <View
            style={{
              minHeight: 52,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 11,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              gap: 12,
            }}
          >
            <View style={{ flex: 1, minWidth: 0, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Bluetooth</Text>
              <Text style={{ fontSize: 13, lineHeight: 18, color: ui.secondary }}>
                {btOn ? "Enabled · Ready for accessories" : "Off"}
              </Text>
            </View>
            <SettingsSwitch
              ui={ui}
              on={btOn}
              onToggle={() =>
                onApply({ bluetoothEnabled: !btOn }, btOn ? "Bluetooth Off" : "Bluetooth On")
              }
            />
          </View>
        </View>
        {btOn ? (
          <Text style={{ fontSize: 12, lineHeight: 17, color: ui.muted, paddingHorizontal: 6 }}>
            Now discoverable as "EwokOS Device".
          </Text>
        ) : null}
      </View>

      {btOn ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
            MY DEVICES
          </Text>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 12,
              borderWidth: 1,
              borderColor: ui.hairline,
              overflow: "hidden",
            }}
          >
            {BT_DEVICES.map((dev, idx) => {
              const isConn = () => Boolean(btConnected()[dev.id]);
              return (
                <Button
                  key={dev.id}
                  onPress={() => toggleDevice(dev)}
                  hoverStyle={{ backgroundColor: ui.rowHover }}
                  style={{
                    minHeight: 52,
                    paddingHorizontal: compact ? 14 : 16,
                    paddingVertical: 10,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                    borderBottomWidth: idx < BT_DEVICES.length - 1 ? 1 : 0,
                    borderColor: ui.hairline,
                    backgroundColor: "transparent",
                    gap: 10,
                  }}
                >
                  <View style={{ flex: 1, minWidth: 0, gap: 2 }}>
                    <Text numberOfLines={1} style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>
                      {dev.name}
                    </Text>
                    <Text style={{ fontSize: 12, color: ui.secondary }}>
                      {() => (isConn() ? `${dev.kind} · Battery ${dev.battery}` : dev.kind)}
                    </Text>
                  </View>
                  <Text
                    style={{
                      fontSize: 13,
                      fontWeight: "500",
                      color: isConn() ? ui.accent : ui.muted,
                    }}
                  >
                    {() => (isConn() ? "Connected" : "Not Connected")}
                  </Text>
                </Button>
              );
            })}
          </View>
        </View>
      ) : null}

      {btOn ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
            OTHER DEVICES
          </Text>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 12,
              borderWidth: 1,
              borderColor: ui.hairline,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 14,
            }}
          >
            <Text style={{ fontSize: 13, lineHeight: 18, color: ui.muted }}>
              Searching for nearby Bluetooth accessories…
            </Text>
          </View>
        </View>
      ) : null}
    </View>
  );
}

export function AboutPane(props: {
  ui: Palette;
  display: DisplayInfo;
  gpu: GpuInfo;
  shellMode: "desktop" | "mobile" | "loading";
  compact?: boolean;
}) {
  const { ui, display: d, gpu: g, shellMode, compact = false } = props;
  const curW = d.physicalWidth ?? d.width ?? 2752;
  const curH = d.physicalHeight ?? d.height ?? 2064;
  const scale = d.scale ?? 2;
  const modelName =
    curW === 1260 && curH === 2736
      ? "iPhone Air"
      : curW === 2736 && curH === 1260
        ? "iPhone Air (Landscape)"
        : curW === 2752 && curH >= 2000
          ? 'iPad Pro 13"'
          : "EwokOS Workstation";

  const rows: Array<[string, string]> = [
    ["Name", "EwokOS Device"],
    ["Software Version", "EwokOS 1.3 (Desk v1.3)"],
    ["Model Name", modelName],
    ["Interface Mode", shellMode === "desktop" ? "Desktop" : "Mobile / Pad"],
    ["Architecture", "ARM64 (aarch64-virt)"],
    ["Display", `${curW} × ${curH} @${scale}x`],
    ["Graphics", g.g2d ? "G2D Hardware Accelerated" : "Software Compositor"],
    ["Compositor", "deskd (Desk Protocol v1.3)"],
    ["App Runtime", "Pure Native /bin/nsh"],
    ["Kernel", "EwokOS Micro-Kernel"],
    ["Serial Number", "EWOK-A64-2026-1301"],
  ];

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View
        style={{
          backgroundColor: ui.card,
          borderRadius: 12,
          borderWidth: 1,
          borderColor: ui.hairline,
          padding: compact ? 16 : 20,
          flexDirection: "row",
          alignItems: "center",
          gap: 14,
        }}
      >
        <View
          style={{
            width: 52,
            height: 52,
            borderRadius: 14,
            backgroundColor: ui.accent,
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <Text style={{ fontSize: 22, fontWeight: "700", color: ui.onAccent }}>E</Text>
        </View>
        <View style={{ flex: 1, minWidth: 0, gap: 3 }}>
          <Text style={{ fontSize: 18, fontWeight: "700", color: ui.text }}>EwokOS</Text>
          <Text style={{ fontSize: 13, lineHeight: 18, color: ui.secondary }}>
            Version 1.3 · AArch64 Micro-Kernel OS
          </Text>
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          DEVICE INFORMATION
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 12,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          {rows.map(([label, val], idx) => (
            <View
              key={label}
              style={{
                minHeight: 46,
                paddingHorizontal: compact ? 14 : 16,
                paddingVertical: 10,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
                borderBottomWidth: idx < rows.length - 1 ? 1 : 0,
                borderColor: ui.hairline,
                gap: 12,
              }}
            >
              <Text style={{ fontSize: 14, fontWeight: "500", color: ui.text }}>{label}</Text>
              <Text
                numberOfLines={1}
                style={{ fontSize: 14, color: ui.secondary, textAlign: "right" }}
              >
                {val}
              </Text>
            </View>
          ))}
        </View>
      </View>
    </View>
  );
}
