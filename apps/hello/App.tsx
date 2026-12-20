// Hello EwokOS — native pixel-GUI app styled to Apple macOS Dark Mode HIG
// running natively on EwokOS Desktop via `/bin/nsh` (`nsh-ewokos-runtime`).

import { host, mount, Scroll, signal, Text, View } from "nsh";
import { Button, Input } from "nsh/base";
import { Window } from "nsh/desktop";

interface HigPalette {
  windowBg: string;
  sidebarBg: string;
  groupBg: string;
  fieldBg: string;
  controlBg: string;
  controlHover: string;
  controlActive: string;
  rowHover: string;
  separator: string;
  hairline: string;
  controlBorder: string;
  fieldBorder: string;
  label: string;
  secondaryLabel: string;
  tertiaryLabel: string;
  blue: string;
  blueHover: string;
  blueActive: string;
  green: string;
  greenFill: string;
  orange: string;
}

function buildHig(theme: string, accent?: string): HigPalette {
  const acc = accent && /^#[0-9a-fA-F]{6}$/.test(accent)
    ? accent
    : theme === "apple-light"
      ? "#007aff"
      : theme === "midnight-ocean"
        ? "#38bdf8"
        : theme === "emerald-noir"
          ? "#34d399"
          : "#0a84ff";
  if (theme === "apple-light") {
    return {
      windowBg: "#f5f6f9",
      sidebarBg: "#eceef2",
      groupBg: "#ffffff",
      fieldBg: "#ffffff",
      controlBg: "#ffffff",
      controlHover: "#e9ecf2",
      controlActive: "#dfe3ec",
      rowHover: "#e8ecf4",
      separator: "#d8dce3",
      hairline: "#e6e8ee",
      controlBorder: "#cfd4de",
      fieldBorder: "#cfd4de",
      label: "#1d1d1f",
      secondaryLabel: "#515154",
      tertiaryLabel: "#7c7c82",
      blue: acc,
      blueHover: acc,
      blueActive: acc,
      green: "#248a3d",
      greenFill: "#e3f6e8",
      orange: "#c96a00",
    };
  }
  if (theme === "midnight-ocean") {
    return {
      windowBg: "#0f172a",
      sidebarBg: "#121c30",
      groupBg: "#17233b",
      fieldBg: "#0c1322",
      controlBg: "#21314f",
      controlHover: "#2c4066",
      controlActive: "#1a2842",
      rowHover: "#1b2944",
      separator: "#273a5c",
      hairline: "#1e2e4a",
      controlBorder: "#324970",
      fieldBorder: "#2a3e61",
      label: "#f0f7ff",
      secondaryLabel: "#9bb3d4",
      tertiaryLabel: "#6c84a6",
      blue: acc,
      blueHover: acc,
      blueActive: acc,
      green: "#34d399",
      greenFill: "#123428",
      orange: "#fbbf24",
    };
  }
  if (theme === "emerald-noir") {
    return {
      windowBg: "#0d1715",
      sidebarBg: "#101d1a",
      groupBg: "#142421",
      fieldBg: "#091210",
      controlBg: "#1d332e",
      controlHover: "#27443d",
      controlActive: "#172925",
      rowHover: "#182b27",
      separator: "#243d37",
      hairline: "#1c302b",
      controlBorder: "#2e4d46",
      fieldBorder: "#26403a",
      label: "#ecfdf5",
      secondaryLabel: "#9abfb3",
      tertiaryLabel: "#6b8f84",
      blue: acc,
      blueHover: acc,
      blueActive: acc,
      green: "#34d399",
      greenFill: "#14382a",
      orange: "#fbbf24",
    };
  }
  return {
    windowBg: "#1c1c1e",
    sidebarBg: "#232326",
    groupBg: "#262629",
    fieldBg: "#19191b",
    controlBg: "#36363a",
    controlHover: "#434348",
    controlActive: "#2d2d31",
    rowHover: "#2f2f33",
    separator: "#38383a",
    hairline: "#313134",
    controlBorder: "#48484d",
    fieldBorder: "#3e3e42",
    label: "#f5f5f7",
    secondaryLabel: "#aeaeb2",
    tertiaryLabel: "#8e8e93",
    blue: acc,
    blueHover: "#2b95ff",
    blueActive: "#0071e3",
    green: "#30d158",
    greenFill: "#1a3322",
    orange: "#ff9f0a",
  };
}

const themeRev = signal(0);
let activeThemeId = "macos-dark";
let activeAccent = "#0a84ff";
let hig: HigPalette = buildHig(activeThemeId, activeAccent);

function applySystemTheme(theme?: string, accent?: string) {
  const nextTheme = theme || activeThemeId;
  const nextAccent = accent !== undefined ? accent : activeAccent;
  if (nextTheme === activeThemeId && nextAccent === activeAccent) return;
  activeThemeId = nextTheme;
  activeAccent = nextAccent;
  hig = buildHig(activeThemeId, activeAccent);
  themeRev.set(themeRev() + 1);
}

type TabId = "general" | "controls" | "activity";

function SectionHeader(props: { children: any }) {
  return (
    <Text
      style={{
        fontSize: 15,
        fontWeight: "600",
        color: hig.secondaryLabel,
        paddingHorizontal: 4,
      }}
    >
      {props.children}
    </Text>
  );
}

function GroupedBox(props: { children: any; style?: any }) {
  return (
    <View
      style={{
        backgroundColor: hig.groupBg,
        borderRadius: 12,
        borderWidth: 1,
        borderColor: hig.separator,
        boxShadow: "0 6 18 rgba(0, 0, 0, 0.22)",
        flexDirection: "column",
        ...(props.style ?? {}),
      }}
    >
      {props.children}
    </View>
  );
}

function SidebarItem(props: {
  label: string;
  count?: string;
  active: boolean;
  onPress: () => void;
}) {
  return (
    <Button
      onPress={props.onPress}
      hoverStyle={{
        backgroundColor: props.active ? hig.blue : hig.rowHover,
      }}
      activeStyle={{
        backgroundColor: props.active ? hig.blueActive : hig.controlActive,
      }}
      style={{
        flexDirection: "row",
        alignItems: "center",
        justifyContent: "space-between",
        height: 40,
        paddingHorizontal: 14,
        borderRadius: 9,
        backgroundColor: props.active ? hig.blue : "transparent",
      }}
    >
      <Text
        style={{
          fontSize: 17,
          fontWeight: props.active ? "600" : "400",
          color: props.active ? "#ffffff" : hig.label,
        }}
      >
        {props.label}
      </Text>
      {props.count ? (
        <View
          style={{
            backgroundColor: props.active ? "#0066cc" : hig.controlBg,
            borderRadius: 999,
            paddingHorizontal: 9,
            paddingVertical: 2,
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <Text
            style={{
              fontSize: 14,
              fontWeight: "600",
              color: props.active ? "#ffffff" : hig.secondaryLabel,
            }}
          >
            {props.count}
          </Text>
        </View>
      ) : null}
    </Button>
  );
}

function AccentButton(props: { onPress: () => void; children: any }) {
  return (
    <Button
      onPress={props.onPress}
      hoverStyle={{ backgroundColor: hig.blueHover }}
      activeStyle={{ backgroundColor: hig.blueActive }}
      style={{
        backgroundColor: hig.blue,
        borderRadius: 8,
        paddingHorizontal: 18,
        height: 38,
        alignItems: "center",
        justifyContent: "center",
      }}
    >
      <Text style={{ fontSize: 16, fontWeight: "600", color: "#ffffff" }}>
        {props.children}
      </Text>
    </Button>
  );
}

function PushButton(props: { onPress: () => void; children: any }) {
  return (
    <Button
      onPress={props.onPress}
      hoverStyle={{ backgroundColor: hig.controlHover }}
      activeStyle={{ backgroundColor: hig.controlActive }}
      style={{
        backgroundColor: hig.controlBg,
        borderRadius: 8,
        borderWidth: 1,
        borderColor: hig.controlBorder,
        paddingHorizontal: 16,
        height: 38,
        alignItems: "center",
        justifyContent: "center",
      }}
    >
      <Text style={{ fontSize: 16, fontWeight: "500", color: hig.label }}>
        {props.children}
      </Text>
    </Button>
  );
}

function MetricColumn(props: {
  label: string;
  value: string;
  detail: string;
  valueColor?: string;
  last?: boolean;
}) {
  return (
    <View
      style={{
        flex: 1,
        paddingHorizontal: 22,
        paddingVertical: 18,
        gap: 6,
        borderRightWidth: props.last ? 0 : 1,
        borderRightColor: hig.hairline,
      }}
    >
      <Text style={{ fontSize: 15, color: hig.secondaryLabel }}>
        {props.label}
      </Text>
      <Text
        style={{
          fontSize: 30,
          fontWeight: "600",
          color: props.valueColor ?? hig.label,
        }}
      >
        {props.value}
      </Text>
      <Text style={{ fontSize: 14, color: hig.tertiaryLabel }}>
        {props.detail}
      </Text>
    </View>
  );
}

function SettingsRow(props: {
  label: string;
  value: string;
  valueColor?: string;
  last?: boolean;
}) {
  return (
    <View
      style={{
        flexDirection: "row",
        alignItems: "center",
        justifyContent: "space-between",
        paddingVertical: 13,
        borderBottomWidth: props.last ? 0 : 1,
        borderBottomColor: hig.hairline,
      }}
    >
      <Text style={{ fontSize: 16, color: hig.label }}>{props.label}</Text>
      <Text
        style={{
          fontSize: 16,
          color: props.valueColor ?? hig.secondaryLabel,
        }}
      >
        {props.value}
      </Text>
    </View>
  );
}

function App() {
  const activeTab = signal<TabId>("general");
  const count = signal(3);
  const draft = signal("");
  const events = signal<string[]>([
    "12:00:01  Connected to /bin/nsh (Direct /dev/desk)",
    "12:00:01  Mounted Taffy Flexbox pixel layout tree",
    "12:00:02  Loaded Sarasa Mono SC TrueType metrics",
    "12:00:02  Compositor ready · libdui v0.2",
  ]);

  const appendEvent = (msg: string) => {
    const idx = events().length + 1;
    const stamp = `12:00:${String(idx).padStart(2, "0")}`;
    events.set([`${stamp}  ${msg}`, ...events()]);
  };

  const increment = () => {
    const next = count() + 1;
    count.set(next);
    appendEvent(`Counter incremented to ${next}`);
  };

  const decrement = () => {
    const next = Math.max(0, count() - 1);
    count.set(next);
    appendEvent(`Counter decremented to ${next}`);
  };

  const resetCount = () => {
    count.set(0);
    appendEvent("Counter reset to 0");
  };

  const submitNote = () => {
    const trimmed = draft().trim();
    if (!trimmed) return;
    appendEvent(`Note: ${trimmed}`);
    draft.set("");
  };

  const progressPct = () => Math.min(100, Math.round((count() / 12) * 100));

  const pageTitle = () =>
    activeTab() === "controls"
      ? "Controls"
      : activeTab() === "activity"
        ? "Activity"
        : "General";

  const pageSubtitle = () =>
    activeTab() === "controls"
      ? "Interactive buttons, progress indicator, and native text input"
      : activeTab() === "activity"
        ? "Live Desk event stream with clipped scrolling"
        : "Native pixel GUI built with macOS Human Interface Guidelines";

  const loadSystemTheme = async () => {
    if (!host.available()) return;
    try {
      const [th, sh] = await Promise.all([
        host.call("ewok.fs.read", { path: "/etc/desk/theme.json" }).catch(() => null),
        host.call("ewok.fs.read", { path: "/etc/desk/shell.json" }).catch(() => null),
      ]);
      const thJson = (th as any)?.text ? JSON.parse((th as any).text) : null;
      const shJson = (sh as any)?.text ? JSON.parse((sh as any).text) : null;
      applySystemTheme(thJson?.theme, shJson?.accent);
    } catch {}
  };

  if (host.available()) {
    host.on("ewok.settings.changed", (ev: any) => {
      if (ev && typeof ev === "object") {
        applySystemTheme(
          typeof ev.theme === "string" ? ev.theme : undefined,
          typeof ev.accent === "string" ? ev.accent : undefined,
        );
      }
    });
    setTimeout(() => {
      void loadSystemTheme();
    }, 0);
  }

  return (
    <View style={{ flex: 1, width: "100%", height: "100%" }}>
      {() => {
        void themeRev();
        return (
    <View
      style={{
        flex: 1,
        flexDirection: "row",
        backgroundColor: hig.windowBg,
      }}
    >
      {/* macOS Source-List Sidebar */}
      <View
        style={{
          width: 256,
          backgroundColor: hig.sidebarBg,
          borderRightWidth: 1,
          borderRightColor: hig.separator,
          paddingHorizontal: 14,
          paddingVertical: 20,
          gap: 20,
          flexDirection: "column",
        }}
      >
        {/* App Identity Header */}
        <View
          style={{
            flexDirection: "row",
            alignItems: "center",
            gap: 12,
            paddingHorizontal: 6,
          }}
        >
          <View
            style={{
              width: 42,
              height: 42,
              borderRadius: 10,
              backgroundImage: "linear-gradient(180deg, #2997ff, #0071e3)",
              alignItems: "center",
              justifyContent: "center",
              boxShadow: "0 4 12 rgba(0, 0, 0, 0.28)",
            }}
          >
            <Text style={{ fontSize: 20, fontWeight: "700", color: "#ffffff" }}>
              E
            </Text>
          </View>
          <View style={{ flexDirection: "column", gap: 2 }}>
            <Text style={{ fontSize: 18, fontWeight: "600", color: hig.label }}>
              EwokOS
            </Text>
            <Text style={{ fontSize: 14, color: hig.tertiaryLabel }}>
              Desktop 0.2
            </Text>
          </View>
        </View>

        {/* Source List Group */}
        <View style={{ flexDirection: "column", gap: 4 }}>
          <Text
            style={{
              fontSize: 14,
              fontWeight: "600",
              color: hig.tertiaryLabel,
              paddingHorizontal: 12,
              marginBottom: 4,
            }}
          >
            Workspace
          </Text>
          <SidebarItem
            label="General"
            active={activeTab() === "general"}
            onPress={() => activeTab.set("general")}
          />
          <SidebarItem
            label="Controls"
            count={String(count())}
            active={activeTab() === "controls"}
            onPress={() => activeTab.set("controls")}
          />
          <SidebarItem
            label="Activity"
            count={String(events().length)}
            active={activeTab() === "activity"}
            onPress={() => activeTab.set("activity")}
          />
        </View>

        <View style={{ flex: 1 }} />

        {/* Subtle Connection Footer */}
        <View
          style={{
            flexDirection: "row",
            alignItems: "center",
            gap: 10,
            paddingHorizontal: 10,
            paddingVertical: 10,
            borderTopWidth: 1,
            borderTopColor: hig.hairline,
          }}
        >
          <View
            style={{
              width: 9,
              height: 9,
              borderRadius: 999,
              backgroundColor: hig.green,
            }}
          />
          <View style={{ flexDirection: "column", gap: 2 }}>
            <Text style={{ fontSize: 15, color: hig.label }}>Native /bin/nsh</Text>
            <Text style={{ fontSize: 14, color: hig.tertiaryLabel }}>
              Direct /dev/desk
            </Text>
          </View>
        </View>
      </View>

      {/* Main Content Canvas */}
      <View
        style={{
          flex: 1,
          minWidth: 0,
          paddingHorizontal: 30,
          paddingVertical: 26,
          gap: 22,
          flexDirection: "column",
        }}
      >
        {/* macOS Page Header */}
        <View
          style={{
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
          }}
        >
          <View style={{ flexDirection: "column", gap: 4 }}>
            <Text style={{ fontSize: 28, fontWeight: "700", color: hig.label }}>
              {pageTitle()}
            </Text>
            <Text style={{ fontSize: 16, color: hig.secondaryLabel }}>
              {pageSubtitle()}
            </Text>
          </View>

          <View
            style={{
              flexDirection: "row",
              alignItems: "center",
              gap: 8,
              backgroundColor: hig.greenFill,
              borderRadius: 999,
              borderWidth: 1,
              borderColor: "#254d33",
              paddingHorizontal: 14,
              paddingVertical: 6,
            }}
          >
            <View
              style={{
                width: 8,
                height: 8,
                borderRadius: 999,
                backgroundColor: hig.green,
              }}
            />
            <Text style={{ fontSize: 15, fontWeight: "600", color: hig.green }}>
              Connected
            </Text>
          </View>
        </View>

        {/* Grouped Summary Strip (Apple Settings inset grouped layout) */}
        <GroupedBox style={{ flexDirection: "row" }}>
          <MetricColumn
            label="Interactions"
            value={String(count())}
            detail="Pixel hit-tested"
            valueColor={hig.blue}
          />
          <MetricColumn
            label="Typography"
            value="14–30px"
            detail="TrueType skrifa"
          />
          <MetricColumn
            label="Activity Log"
            value={String(events().length)}
            detail="Clipped ScrollView"
            valueColor={hig.green}
            last
          />
        </GroupedBox>

        {/* Main Workspace Split */}
        <View style={{ flex: 1, flexDirection: "row", gap: 22 }}>
          {/* Left: Interactive Controls + Notes + Activity List */}
          <View style={{ flex: 1, minWidth: 0, gap: 10, flexDirection: "column" }}>
            <SectionHeader>
              {activeTab() === "activity" ? "Activity Feed" : "Controls & Notes"}
            </SectionHeader>

            <GroupedBox style={{ flex: 1, padding: 20, gap: 18 }}>
              {/* Progress Bar Row */}
              <View style={{ flexDirection: "column", gap: 10 }}>
                <View
                  style={{
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                  }}
                >
                  <Text style={{ fontSize: 17, fontWeight: "600", color: hig.label }}>
                    Session Progress
                  </Text>
                  <Text style={{ fontSize: 16, color: hig.secondaryLabel }}>
                    {`${progressPct()}%`}
                  </Text>
                </View>

                <View
                  style={{
                    height: 8,
                    borderRadius: 999,
                    backgroundColor: hig.controlBg,
                    overflow: "hidden",
                  }}
                >
                  <View
                    style={{
                      width: `${progressPct()}%`,
                      height: 8,
                      borderRadius: 999,
                      backgroundColor: hig.blue,
                    }}
                  />
                </View>
              </View>

              {/* Standard macOS Push Buttons */}
              <View style={{ flexDirection: "row", gap: 10, alignItems: "center" }}>
                <AccentButton onPress={increment}>Increment</AccentButton>
                <PushButton onPress={decrement}>Decrement</PushButton>
                <PushButton onPress={resetCount}>Reset</PushButton>
              </View>

              {/* macOS Recessed Input Field */}
              <View style={{ flexDirection: "row", gap: 10, alignItems: "center" }}>
                <Input
                  value={draft()}
                  onChange={({ value }: { value: string }) => draft.set(value)}
                  onSubmit={({ text }: { text: string }) => {
                    draft.set(text);
                    submitNote();
                  }}
                  placeholder="Add a note and press Return..."
                  style={{
                    flex: 1,
                    height: 40,
                    backgroundColor: hig.fieldBg,
                    borderRadius: 8,
                    borderWidth: 1,
                    borderColor: hig.fieldBorder,
                    paddingHorizontal: 14,
                    color: hig.label,
                    fontSize: 16,
                  }}
                />
                <AccentButton onPress={submitNote}>Add</AccentButton>
              </View>

              {/* Inset Scrollable List with 1px Hairline Dividers */}
              <Scroll
                style={{
                  flex: 1,
                  backgroundColor: hig.fieldBg,
                  borderRadius: 10,
                  borderWidth: 1,
                  borderColor: hig.hairline,
                }}
              >
                <View style={{ paddingHorizontal: 16, paddingVertical: 4 }}>
                  {events().map((line, i) => (
                    <View
                      key={String(i)}
                      style={{
                        paddingVertical: 12,
                        borderBottomWidth: i === events().length - 1 ? 0 : 1,
                        borderBottomColor: hig.hairline,
                      }}
                    >
                      <Text
                        style={{
                          fontSize: 14,
                          color: i === 0 ? hig.label : hig.secondaryLabel,
                        }}
                      >
                        {line}
                      </Text>
                    </View>
                  ))}
                </View>
              </Scroll>
            </GroupedBox>
          </View>

          {/* Right: macOS System Information Grouped Table */}
          <View style={{ width: 344, gap: 10, flexDirection: "column" }}>
            <SectionHeader>System Information</SectionHeader>

            <GroupedBox style={{ paddingHorizontal: 18, paddingVertical: 4 }}>
              <SettingsRow label="Backend" value="ewokos" />
              <SettingsRow label="Layout" value="Taffy Flexbox" />
              <SettingsRow label="TUI Engine" value="None" valueColor={hig.green} />
              <SettingsRow label="Typography" value="skrifa TTF" />
              <SettingsRow label="Protocol" value="Desk Protocol v1.0" />
              <SettingsRow label="Renderer" value="libdui v0.2" />
              <SettingsRow
                label="Active View"
                value={pageTitle()}
                valueColor={hig.blue}
                last
              />
            </GroupedBox>

            <Text
              style={{
                fontSize: 14,
                color: hig.tertiaryLabel,
                paddingHorizontal: 6,
              }}
            >
              Hover controls, click buttons, scroll the list with the wheel, or press Tab to move focus.
            </Text>
          </View>
        </View>
      </View>
    </View>
        );
      }}
    </View>
  );
}

mount(() => (
  <Window id="main" defaultSize={{ width: 1180, height: 880 }}>
    {App}
  </Window>
));
