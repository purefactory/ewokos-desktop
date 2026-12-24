// Apple-style Network / Wi-Fi (/dev/net0, /dev/wl0), Bluetooth (/dev/bt0), and About panes.

import { host, signal, Text, View } from "nsh";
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

export interface LiveNetInfo {
  available: boolean;
  connected: boolean;
  kind: string;
  interface: string;
  linkDev: string;
  ip: string;
  netmask: string;
  gateway: string;
  broadcast: string;
  mac: string;
  reason?: string;
}

export interface LiveWifiState {
  available: boolean;
  connected: boolean;
  state: string;
  ssid: string;
  bssid: string;
  rssi: number;
  channel: number;
  auth: string;
  mac: string;
  reason?: string;
  net?: LiveNetInfo;
}

export interface LiveWifiEntry {
  ssid: string;
  bssid?: string;
  auth?: string;
  cipher?: string;
  rssi?: number;
  channel?: number;
  connected?: boolean;
}

export interface LiveBtState {
  available: boolean;
  powered: boolean;
  ready: boolean;
  scanning: boolean;
  deviceCount: number;
  pending: number;
  reason?: string;
}

export interface LiveBtDevice {
  addr: string;
  name: string;
  cod: number;
  rssi: number;
  connected: boolean;
  paired: boolean;
}

export const liveNet = signal<LiveNetInfo>({
  available: false,
  connected: false,
  kind: "none",
  interface: "",
  linkDev: "",
  ip: "",
  netmask: "",
  gateway: "",
  broadcast: "",
  mac: "",
});

export const liveWifi = signal<LiveWifiState>({
  available: false,
  connected: false,
  state: "loading",
  ssid: "",
  bssid: "",
  rssi: 0,
  channel: 0,
  auth: "",
  mac: "",
});

export const liveWifiList = signal<LiveWifiEntry[]>([]);
export const liveBt = signal<LiveBtState>({
  available: false,
  powered: false,
  ready: false,
  scanning: false,
  deviceCount: 0,
  pending: 0,
});
export const liveBtDevices = signal<LiveBtDevice[]>([]);
const connectivityLoaded = signal(false);
const wifiBusy = signal(false);
const btBusy = signal(false);
const probeMsg = signal<string>("");

export async function refreshConnectivity(): Promise<void> {
  try {
    const [wRes, nRes, bRes] = await Promise.all([
      host.call<LiveWifiState>("ewok.wifi.state", {}).catch(() => null),
      host.call<LiveNetInfo>("ewok.net.info", {}).catch(() => null),
      host.call<LiveBtState>("ewok.bt.state", {}).catch(() => null),
    ]);
    if (nRes && typeof nRes === "object") {
      liveNet.set(nRes);
    } else if (wRes?.net) {
      liveNet.set(wRes.net);
    }
    if (wRes && typeof wRes === "object") {
      liveWifi.set(wRes);
      if (wRes.available) {
        const lRes = await host.call<{ networks?: LiveWifiEntry[] }>("ewok.wifi.list", {}).catch(() => null);
        liveWifiList.set(Array.isArray(lRes?.networks) ? lRes.networks : []);
      } else {
        liveWifiList.set([]);
      }
    }
    if (bRes && typeof bRes === "object") {
      liveBt.set(bRes);
      if (bRes.available) {
        const dRes = await host.call<{ devices?: LiveBtDevice[] }>("ewok.bt.devices", {}).catch(() => null);
        liveBtDevices.set(Array.isArray(dRes?.devices) ? dRes.devices : []);
      } else {
        liveBtDevices.set([]);
      }
    }
  } finally {
    connectivityLoaded.set(true);
  }
}

function rssiToBars(rssi?: number): number {
  if (typeof rssi !== "number" || rssi === 0) return 1;
  if (rssi >= -55) return 3;
  if (rssi >= -72) return 2;
  return 1;
}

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
  const { ui, compact = false, onApply } = props;
  if (!connectivityLoaded()) {
    void refreshConnectivity();
  }

  const wifi = liveWifi();
  const net = liveNet();
  const networks = liveWifiList();
  const otherNetworks = networks.filter((n) => n.ssid && n.ssid !== wifi.ssid);

  const handleScan = () => {
    if (wifiBusy()) return;
    wifiBusy.set(true);
    void (async () => {
      try {
        if (wifi.available) {
          await host.call("ewok.wifi.scan", {}).catch(() => null);
        }
        await refreshConnectivity();
        onApply({}, wifi.available ? "Scanned Wi-Fi networks" : "Refreshed network state");
      } finally {
        wifiBusy.set(false);
      }
    })();
  };

  const handleJoin = (ssid: string) => {
    if (wifiBusy() || !wifi.available) return;
    wifiBusy.set(true);
    void (async () => {
      try {
        const res = await host
          .call<{ ok?: boolean; error?: string }>("ewok.wifi.connect", { ssid, password: "" })
          .catch(() => null);
        await refreshConnectivity();
        onApply(
          { wifiNetwork: ssid, wifiEnabled: true },
          res?.ok ? `Connecting to ${ssid}` : res?.error || `Failed to join ${ssid}`,
        );
      } finally {
        wifiBusy.set(false);
      }
    })();
  };

  const handleProbe = () => {
    const target = net.gateway || "10.0.2.2";
    probeMsg.set(`Testing ${target}…`);
    void (async () => {
      const res = await host
        .call<{ reachable?: boolean; rttMs?: number; error?: string }>("ewok.net.probe", {
          host: target,
          port: 80,
          timeoutMs: 2000,
        })
        .catch(() => null);
      if (res?.reachable) {
        probeMsg.set(`Gateway ${target}:80 reachable (${res.rttMs ?? 0} ms)`);
      } else {
        const res2 = await host
          .call<{ reachable?: boolean; rttMs?: number; error?: string }>("ewok.net.probe", {
            host: target,
            port: 22,
            timeoutMs: 2000,
          })
          .catch(() => null);
        if (res2?.reachable) {
          probeMsg.set(`Gateway ${target}:22 reachable (${res2.rttMs ?? 0} ms)`);
        } else {
          probeMsg.set(`IP ${net.ip || "none"} · ${res?.error || "Gateway TCP port closed (net0 active)"}`);
        }
      }
    })();
  };

  const headerTitle = wifi.available ? "Wi-Fi" : "Network (Ethernet)";
  const headerSub = wifi.available
    ? wifi.connected
      ? `Connected to ${wifi.ssid}`
      : `State: ${wifi.state || "disconnected"}`
    : net.connected
      ? `Connected via ${net.linkDev || "/dev/eth0"} (${net.ip})`
      : net.reason || "No active network link";

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      {/* Live Network / Wi-Fi status card */}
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
            borderBottomWidth: wifi.available && wifi.connected ? 1 : 0,
            borderColor: ui.hairline,
            gap: 12,
          }}
        >
          <View style={{ flex: 1, minWidth: 0, gap: 2 }}>
            <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>{headerTitle}</Text>
            <Text style={{ fontSize: 13, lineHeight: 18, color: ui.secondary }}>{headerSub}</Text>
          </View>
          <Button
            onPress={handleScan}
            style={{
              paddingHorizontal: 12,
              paddingVertical: 6,
              borderRadius: 8,
              backgroundColor: ui.control,
            }}
          >
            <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>
              {wifiBusy() ? "…" : wifi.available ? "Scan" : "Refresh"}
            </Text>
          </Button>
        </View>

        {wifi.available && wifi.connected ? (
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
                  {wifi.ssid}
                </Text>
                <Text style={{ fontSize: 12, color: ui.secondary }}>
                  {`${wifi.auth || "Wi-Fi"} · Ch ${wifi.channel || "-"} · ${wifi.rssi || 0} dBm`}
                </Text>
              </View>
            </View>
            <SignalBars bars={rssiToBars(wifi.rssi)} color={ui.accent} muted={ui.control} />
          </View>
        ) : null}
      </View>

      {!wifi.available ? (
        <Text style={{ fontSize: 12, lineHeight: 17, color: ui.muted, paddingHorizontal: 6 }}>
          {wifi.reason || "No Wi-Fi hardware (/dev/wl0 not mounted). Using live wired interface /dev/net0."}
        </Text>
      ) : null}

      {/* Real live NETWORK DETAILS from /dev/net0 */}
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
            ["Status", net.connected ? "Connected (DHCP)" : net.available ? "No IP Assigned" : "Offline"],
            ["IP Address", net.ip || "—"],
            ["Subnet Mask", net.netmask || "—"],
            ["Router", net.gateway || "—"],
            ["MAC Address", net.mac || "—"],
            ["Interface", net.available ? `${net.linkDev || "/dev/eth0"} → ${net.interface || "/dev/net0"}` : "None"],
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
        {net.connected ? (
          <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between", paddingHorizontal: 4, gap: 10 }}>
            <Text style={{ fontSize: 12, color: ui.muted, flex: 1 }}>
              {probeMsg() || "SSH daemon listening on port 22 for LAN connections."}
            </Text>
            <Button
              onPress={handleProbe}
              style={{
                paddingHorizontal: 10,
                paddingVertical: 5,
                borderRadius: 7,
                backgroundColor: ui.control,
              }}
            >
              <Text style={{ fontSize: 12, fontWeight: "500", color: ui.text }}>Test Link</Text>
            </Button>
          </View>
        ) : null}
      </View>

      {/* Nearby real Wi-Fi networks when /dev/wl0 is present */}
      {wifi.available ? (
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
            {otherNetworks.length === 0 ? (
              <View style={{ paddingHorizontal: compact ? 14 : 16, paddingVertical: 14 }}>
                <Text style={{ fontSize: 13, color: ui.muted }}>
                  No other Wi-Fi networks found. Tap Scan to refresh.
                </Text>
              </View>
            ) : (
              otherNetworks.map((netItem, idx) => (
                <Button
                  key={netItem.bssid || netItem.ssid}
                  onPress={() => handleJoin(netItem.ssid)}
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
                      {netItem.ssid}
                    </Text>
                    <Text style={{ fontSize: 12, color: ui.secondary }}>
                      {`${netItem.auth || "Open"} · Ch ${netItem.channel || "-"} · ${netItem.rssi ?? 0} dBm`}
                    </Text>
                  </View>
                  <SignalBars bars={rssiToBars(netItem.rssi)} color={ui.secondary} muted={ui.control} />
                </Button>
              ))
            )}
          </View>
        </View>
      ) : null}
    </View>
  );
}

export function BluetoothPane(props: {
  ui: Palette;
  p: SystemPrefs;
  compact?: boolean;
  onApply: (patch: Partial<SystemPrefs>, label: string) => void;
}) {
  const { ui, compact = false, onApply } = props;
  if (!connectivityLoaded()) {
    void refreshConnectivity();
  }

  const bt = liveBt();
  const devices = liveBtDevices();

  const runBtOp = (op: string, addr?: string, label?: string) => {
    if (btBusy() || !bt.available) return;
    btBusy.set(true);
    void (async () => {
      try {
        const res = await host
          .call<{ ok?: boolean; error?: string }>("ewok.bt.cmd", addr ? { op, addr } : { op })
          .catch(() => null);
        await refreshConnectivity();
        onApply({}, res?.ok ? label || `Bluetooth: ${op}` : res?.error || `Bluetooth ${op} failed`);
      } finally {
        btBusy.set(false);
      }
    })();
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
                {!bt.available
                  ? "Unavailable (/dev/bt0 not mounted)"
                  : bt.powered
                    ? bt.scanning
                      ? "On · Scanning nearby devices…"
                      : bt.ready
                        ? "On · Ready (/dev/bt0)"
                        : "Powering on…"
                    : "Off"}
              </Text>
            </View>
            {bt.available ? (
              <SettingsSwitch
                ui={ui}
                on={bt.powered}
                onToggle={() =>
                  runBtOp(bt.powered ? "close" : "open", undefined, bt.powered ? "Bluetooth Off" : "Bluetooth On")
                }
              />
            ) : (
              <Button
                onPress={() => void refreshConnectivity()}
                style={{
                  paddingHorizontal: 12,
                  paddingVertical: 6,
                  borderRadius: 8,
                  backgroundColor: ui.control,
                }}
              >
                <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>Refresh</Text>
              </Button>
            )}
          </View>
        </View>
        <Text style={{ fontSize: 12, lineHeight: 17, color: ui.muted, paddingHorizontal: 6 }}>
          {bt.available
            ? 'Connected to real EwokOS btd driver (/dev/bt0).'
            : bt.reason || "No Bluetooth controller detected (/dev/bt0 not mounted on this platform)."}
        </Text>
      </View>

      {bt.available && bt.powered ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between", paddingHorizontal: 4 }}>
            <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary }}>DEVICES</Text>
            <Button
              onPress={() => runBtOp(bt.scanning ? "stop" : "scan", undefined, bt.scanning ? "Scan stopped" : "Scanning…")}
              style={{
                paddingHorizontal: 10,
                paddingVertical: 5,
                borderRadius: 7,
                backgroundColor: ui.control,
              }}
            >
              <Text style={{ fontSize: 12, fontWeight: "500", color: ui.text }}>
                {bt.scanning ? "Stop Scan" : "Scan"}
              </Text>
            </Button>
          </View>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 12,
              borderWidth: 1,
              borderColor: ui.hairline,
              overflow: "hidden",
            }}
          >
            {devices.length === 0 ? (
              <View style={{ paddingHorizontal: compact ? 14 : 16, paddingVertical: 14 }}>
                <Text style={{ fontSize: 13, lineHeight: 18, color: ui.muted }}>
                  {bt.scanning ? "Searching for nearby Bluetooth devices…" : "No Bluetooth devices discovered yet. Tap Scan."}
                </Text>
              </View>
            ) : (
              devices.map((dev, idx) => (
                <Button
                  key={dev.addr}
                  onPress={() =>
                    runBtOp(
                      dev.connected ? "disconnect" : dev.paired ? "connect" : "pair",
                      dev.addr,
                      dev.connected ? `Disconnected ${dev.name}` : `Connecting ${dev.name}`,
                    )
                  }
                  hoverStyle={{ backgroundColor: ui.rowHover }}
                  style={{
                    minHeight: 52,
                    paddingHorizontal: compact ? 14 : 16,
                    paddingVertical: 10,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                    borderBottomWidth: idx < devices.length - 1 ? 1 : 0,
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
                      {`${dev.addr}${dev.paired ? " · Paired" : ""}${dev.rssi && dev.rssi !== 127 ? ` · ${dev.rssi} dBm` : ""}`}
                    </Text>
                  </View>
                  <Text
                    style={{
                      fontSize: 13,
                      fontWeight: "500",
                      color: dev.connected ? ui.accent : ui.muted,
                    }}
                  >
                    {dev.connected ? "Connected" : dev.paired ? "Not Connected" : "Pair"}
                  </Text>
                </Button>
              ))
            )}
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
