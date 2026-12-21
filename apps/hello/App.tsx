// Hello EwokOS — native pixel-GUI app styled to Apple macOS Dark Mode HIG
// running natively on EwokOS Desktop via `/bin/nsh` (`nsh-ewokos-runtime`).

import { host, mount, Scroll, signal, Text, View } from "nsh";
import { Button, Input } from "nsh/base";
import { Window } from "nsh/desktop";
import { createThemeStore, resolveTokens, type ThemeTokens } from "./shared/theme";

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

function higFromTokens(t: ThemeTokens): HigPalette {
  const light = t["--is-light"];
  const glass = t["--is-glass"];
  const acc = t["--color-accent"];
  return {
    windowBg: t["--bg-window"],
    sidebarBg: t["--bg-sidebar"],
    groupBg: t["--bg-card"],
    fieldBg: t["--bg-field"],
    controlBg: t["--bg-control"],
    controlHover: t["--bg-control-hover"],
    controlActive: t["--bg-control-active"],
    rowHover: t["--bg-hover"],
    separator: t["--border-outer"],
    hairline: t["--border-hairline"],
    controlBorder: t["--border-control"],
    fieldBorder: t["--border-hairline"],
    label: t["--text-primary"],
    secondaryLabel: t["--text-secondary"],
    tertiaryLabel: t["--text-muted"],
    blue: acc,
    blueHover: acc,
    blueActive: acc,
    green: t["--color-success"],
    greenFill: light ? "#e3f6e8" : glass ? "#34d39926" : "#1a3322",
    orange: t["--color-warning"],
  };
}

const themeRev = signal(0);
let hig: HigPalette = higFromTokens(resolveTokens({}));

function applyTokens(tok: ThemeTokens) {
  hig = higFromTokens(tok);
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
        height: 32,
        paddingHorizontal: 10,
        borderRadius: 7,
        backgroundColor: props.active ? hig.blue : "transparent",
      }}
    >
      <Text
        style={{
          fontSize: 13,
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
            paddingHorizontal: 7,
            paddingVertical: 1,
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <Text
            style={{
              fontSize: 11,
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
        borderRadius: 7,
        paddingHorizontal: 13,
        height: 30,
        alignItems: "center",
        justifyContent: "center",
      }}
    >
      <Text style={{ fontSize: 13, fontWeight: "600", color: "#ffffff" }}>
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
        borderRadius: 7,
        borderWidth: 1,
        borderColor: hig.controlBorder,
        paddingHorizontal: 12,
        height: 30,
        alignItems: "center",
        justifyContent: "center",
      }}
    >
      <Text style={{ fontSize: 13, fontWeight: "500", color: hig.label }}>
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
        paddingHorizontal: 16,
        paddingVertical: 12,
        gap: 4,
        borderRightWidth: props.last ? 0 : 1,
        borderRightColor: hig.hairline,
      }}
    >
      <Text style={{ fontSize: 12, color: hig.secondaryLabel }}>
        {props.label}
      </Text>
      <Text
        style={{
          fontSize: 22,
          fontWeight: "600",
          color: props.valueColor ?? hig.label,
        }}
      >
        {props.value}
      </Text>
      <Text style={{ fontSize: 11, color: hig.tertiaryLabel }}>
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
        paddingVertical: 8,
        borderBottomWidth: props.last ? 0 : 1,
        borderBottomColor: hig.hairline,
      }}
    >
      <Text style={{ fontSize: 12, color: hig.label }}>{props.label}</Text>
      <Text
        style={{
          fontSize: 12,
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

  createThemeStore({
    syncBackdrop: true,
    onChange: (tok) => applyTokens(tok),
  });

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
          width: 192,
          backgroundColor: hig.sidebarBg,
          borderRightWidth: 1,
          borderRightColor: hig.separator,
          paddingHorizontal: 10,
          paddingVertical: 14,
          gap: 14,
          flexDirection: "column",
        }}
      >
        {/* App Identity Header */}
        <View
          style={{
            flexDirection: "row",
            alignItems: "center",
            gap: 10,
            paddingHorizontal: 4,
          }}
        >
          <View
            style={{
              width: 32,
              height: 32,
              borderRadius: 8,
              backgroundImage: "linear-gradient(180deg, #2997ff, #0071e3)",
              alignItems: "center",
              justifyContent: "center",
              boxShadow: "0 3 10 rgba(0, 0, 0, 0.28)",
            }}
          >
            <Text style={{ fontSize: 16, fontWeight: "700", color: "#ffffff" }}>
              E
            </Text>
          </View>
          <View style={{ flexDirection: "column", gap: 1 }}>
            <Text style={{ fontSize: 14, fontWeight: "600", color: hig.label }}>
              EwokOS
            </Text>
            <Text style={{ fontSize: 11, color: hig.tertiaryLabel }}>
              Desktop 0.2
            </Text>
          </View>
        </View>

        {/* Source List Group */}
        <View style={{ flexDirection: "column", gap: 3 }}>
          <Text
            style={{
              fontSize: 11,
              fontWeight: "600",
              color: hig.tertiaryLabel,
              paddingHorizontal: 10,
              marginBottom: 2,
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
          <View style={{ flexDirection: "column", gap: 1 }}>
            <Text style={{ fontSize: 12, color: hig.label }}>Native /bin/nsh</Text>
            <Text style={{ fontSize: 11, color: hig.tertiaryLabel }}>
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
          paddingHorizontal: 20,
          paddingVertical: 16,
          gap: 14,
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
          <View style={{ flexDirection: "column", gap: 2 }}>
            <Text style={{ fontSize: 21, fontWeight: "700", color: hig.label }}>
              {pageTitle()}
            </Text>
            <Text style={{ fontSize: 13, color: hig.secondaryLabel }}>
              {pageSubtitle()}
            </Text>
          </View>

          <View
            style={{
              flexDirection: "row",
              alignItems: "center",
              gap: 6,
              backgroundColor: hig.greenFill,
              borderRadius: 999,
              borderWidth: 1,
              borderColor: "#254d33",
              paddingHorizontal: 10,
              paddingVertical: 4,
            }}
          >
            <View
              style={{
                width: 7,
                height: 7,
                borderRadius: 999,
                backgroundColor: hig.green,
              }}
            />
            <Text style={{ fontSize: 12, fontWeight: "600", color: hig.green }}>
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
        <View style={{ flex: 1, flexDirection: "row", gap: 14, minWidth: 0 }}>
          {/* Left: Interactive Controls + Notes + Activity List */}
          <View style={{ flex: 1, minWidth: 0, gap: 8, flexDirection: "column" }}>
            <SectionHeader>
              {activeTab() === "activity" ? "Activity Feed" : "Controls & Notes"}
            </SectionHeader>

            <GroupedBox style={{ flex: 1, padding: 14, gap: 12 }}>
              {/* Progress Bar Row */}
              <View style={{ flexDirection: "column", gap: 7 }}>
                <View
                  style={{
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                  }}
                >
                  <Text style={{ fontSize: 14, fontWeight: "600", color: hig.label }}>
                    Session Progress
                  </Text>
                  <Text style={{ fontSize: 13, color: hig.secondaryLabel }}>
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
                scrollbar={false}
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
          <View style={{ width: 248, gap: 8, flexDirection: "column" }}>
            <SectionHeader>System Information</SectionHeader>

            <GroupedBox style={{ paddingHorizontal: 14, paddingVertical: 4 }}>
              <SettingsRow label="Backend" value="ewokos" />
              <SettingsRow label="Layout" value="Taffy Flexbox" />
              <SettingsRow label="TUI Engine" value="None" valueColor={hig.green} />
              <SettingsRow label="Typography" value="skrifa TTF" />
              <SettingsRow label="Protocol" value="Desk v1.2" />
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
                fontSize: 11,
                color: hig.tertiaryLabel,
                paddingHorizontal: 4,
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
  <Window id="main" transparent defaultSize={{ width: 820, height: 520 }}>
    {App}
  </Window>
));
