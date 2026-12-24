// Keyboard & Input Sources pane for System Settings.
// Mirrors macOS System Settings -> Keyboard -> Text Input -> Input Sources
// and Windows Settings -> Time & Language -> Typing / Language.

import { host, signal, Text, View } from "nsh";
import { Button, Input } from "nsh/base";
import type { Palette } from "./data";
import { DEFAULT_IME_STATE, type ImeState, type InputSourceInfo } from "./shared/ime";

export function KeyboardPane(props: {
  ui: Palette;
  onStatus: (msg: string) => void;
}) {
  const { ui } = props;
  const catalog = signal<InputSourceInfo[]>([]);
  const state = signal<ImeState>(DEFAULT_IME_STATE);
  const testText = signal<string>("");
  const loading = signal<boolean>(true);

  const applyState = (raw: unknown) => {
    if (!raw || typeof raw !== "object") return;
    const st = raw as Partial<ImeState>;
    if (typeof st.activeId === "string" && Array.isArray(st.sources)) {
      state.set({
        ...DEFAULT_IME_STATE,
        ...st,
      } as ImeState);
    }
  };

  const refresh = () => {
    void host
      .call("ewok.ime.catalog", {})
      .then((res: unknown) => {
        const r = res as { catalog?: InputSourceInfo[]; sources?: InputSourceInfo[] } | null;
        const list = Array.isArray(r?.catalog) ? r.catalog : r?.sources;
        if (Array.isArray(list)) catalog.set(list);
      })
      .catch(() => {});
    void host
      .call("ewok.ime.state", {})
      .then((res: unknown) => {
        const r = res as { state?: unknown } | null;
        applyState(r?.state);
        loading.set(false);
      })
      .catch(() => {
        loading.set(false);
      });
  };

  refresh();
  host.on("ewok.ime.state", (payload: unknown) => applyState(payload));

  const selectSource = (src: InputSourceInfo) => {
    void host
      .call("ewok.ime.selectSource", { id: src.id })
      .then((res: unknown) => {
        const r = res as { state?: unknown } | null;
        applyState(r?.state);
        props.onStatus(`Active input source: ${src.name}`);
      })
      .catch(() => {});
  };

  const addSource = (src: InputSourceInfo) => {
    const cur = state();
    if (cur.enabledIds.includes(src.id)) return;
    const nextIds = [...cur.enabledIds, src.id];
    void host
      .call("ewok.ime.setSources", { enabledIds: nextIds, activeId: src.id })
      .then((res: unknown) => {
        const r = res as { state?: unknown } | null;
        applyState(r?.state);
        props.onStatus(`Added ${src.name}`);
      })
      .catch(() => {});
  };

  const removeSource = (src: InputSourceInfo) => {
    const cur = state();
    if (cur.enabledIds.length <= 1) return;
    const nextIds = cur.enabledIds.filter((id) => id !== src.id);
    void host
      .call("ewok.ime.setSources", { enabledIds: nextIds })
      .then((res: unknown) => {
        const r = res as { state?: unknown } | null;
        applyState(r?.state);
        props.onStatus(`Removed ${src.name}`);
      })
      .catch(() => {});
  };

  const toggleFullWidthPunct = () => {
    const next = !state().fullWidthPunct;
    void host
      .call("ewok.ime.setSources", { fullWidthPunct: next })
      .then((res: unknown) => {
        const r = res as { state?: unknown } | null;
        applyState(r?.state);
        props.onStatus(next ? "Chinese punctuation enabled" : "ASCII punctuation enabled");
      })
      .catch(() => {});
  };

  const setSoftKeyboard = (mode: "auto" | "always" | "off") => {
    void host
      .call("ewok.ime.setSources", { softKeyboardMode: mode })
      .then((res: unknown) => {
        const r = res as { state?: unknown } | null;
        applyState(r?.state);
        props.onStatus(`On-screen keyboard: ${mode}`);
      })
      .catch(() => {});
  };

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      {/* Enabled Input Sources */}
      <View style={{ flexDirection: "column", gap: 8 }}>
        <View
          style={{
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
            paddingHorizontal: 4,
          }}
        >
          <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary }}>
            ENABLED INPUT SOURCES
          </Text>
          <Text style={{ fontSize: 12, color: ui.muted }}>
            {() => `${state().sources.length} active · Ctrl+Space to switch`}
          </Text>
        </View>

        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          {() => {
            const st = state();
            return st.sources.map((src, idx) => {
              const active = src.id === st.activeId;
              const canRemove = st.sources.length > 1;
              return (
                <View
                  key={src.id}
                  style={{
                    minHeight: 50,
                    paddingHorizontal: 14,
                    paddingVertical: 8,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                    gap: 10,
                    backgroundColor: active ? ui.rowHover : "transparent",
                    borderBottomWidth: idx < st.sources.length - 1 ? 1 : 0,
                    borderColor: ui.hairline,
                  }}
                >
                  <Button
                    accessible={true}
                    accessibilityLabel={`Select Input Source ${src.name}`}
                    onPress={() => selectSource(src)}
                    style={{
                      flex: 1,
                      flexDirection: "row",
                      alignItems: "center",
                      gap: 11,
                      backgroundColor: "transparent",
                    }}
                  >
                    <View
                      style={{
                        width: 32,
                        height: 24,
                        borderRadius: 6,
                        backgroundColor: active ? ui.accent : ui.surface,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      <Text
                        style={{
                          fontSize: 11,
                          fontWeight: "700",
                          color: active ? ui.onAccent : ui.text,
                        }}
                      >
                        {src.shortLabel}
                      </Text>
                    </View>
                    <View style={{ flex: 1, flexDirection: "column", gap: 1 }}>
                      <View style={{ flexDirection: "row", alignItems: "center", gap: 7 }}>
                        <Text style={{ fontSize: 13, fontWeight: "600", color: ui.text }}>
                          {src.name}
                        </Text>
                        <View
                          style={{
                            paddingHorizontal: 5,
                            paddingVertical: 1,
                            borderRadius: 4,
                            backgroundColor: ui.surface,
                          }}
                        >
                          <Text style={{ fontSize: 10, fontWeight: "600", color: ui.secondary }}>
                            {`${src.kind.toUpperCase()} · ${src.layout.toUpperCase()}`}
                          </Text>
                        </View>
                      </View>
                      <Text style={{ fontSize: 11, color: ui.muted }}>{src.englishName}</Text>
                    </View>
                  </Button>

                  <View style={{ flexDirection: "row", alignItems: "center", gap: 8 }}>
                    {active ? (
                      <Text style={{ fontSize: 11, fontWeight: "600", color: ui.accent }}>
                        Active
                      </Text>
                    ) : null}
                    {canRemove ? (
                      <Button
                        accessible={true}
                        accessibilityLabel={`Remove Input Source ${src.name}`}
                        onPress={() => removeSource(src)}
                        hoverStyle={{ backgroundColor: ui.controlHover }}
                        style={{
                          height: 26,
                          paddingHorizontal: 9,
                          borderRadius: 6,
                          backgroundColor: ui.control,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        <Text style={{ fontSize: 11, fontWeight: "600", color: ui.secondary }}>
                          Remove
                        </Text>
                      </Button>
                    ) : null}
                  </View>
                </View>
              );
            });
          }}
        </View>
      </View>

      {/* Add Input Source Catalog */}
      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          ADD INPUT SOURCE
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          {() => {
            const enabled = new Set(state().enabledIds);
            const avail = catalog().filter((src) => !enabled.has(src.id));
            if (loading()) {
              return (
                <View style={{ padding: 14 }}>
                  <Text style={{ fontSize: 12, color: ui.muted }}>Loading input sources…</Text>
                </View>
              );
            }
            if (avail.length === 0) {
              return (
                <View style={{ padding: 14 }}>
                  <Text style={{ fontSize: 12, color: ui.muted }}>
                    All built-in input sources are enabled.
                  </Text>
                </View>
              );
            }
            return avail.map((src, idx) => (
              <View
                key={src.id}
                style={{
                  minHeight: 48,
                  paddingHorizontal: 14,
                  paddingVertical: 7,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                  gap: 10,
                  borderBottomWidth: idx < avail.length - 1 ? 1 : 0,
                  borderColor: ui.hairline,
                }}
              >
                <View style={{ flex: 1, flexDirection: "row", alignItems: "center", gap: 11 }}>
                  <View
                    style={{
                      width: 32,
                      height: 24,
                      borderRadius: 6,
                      backgroundColor: ui.surface,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Text style={{ fontSize: 11, fontWeight: "700", color: ui.secondary }}>
                      {src.shortLabel}
                    </Text>
                  </View>
                  <View style={{ flex: 1, flexDirection: "column", gap: 1 }}>
                    <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>
                      {`${src.name}  ·  ${src.englishName}`}
                    </Text>
                    <Text style={{ fontSize: 11, color: ui.muted }}>{src.description}</Text>
                  </View>
                </View>
                <Button
                  accessible={true}
                  accessibilityLabel={`Add Input Source ${src.name}`}
                  onPress={() => addSource(src)}
                  hoverStyle={{ backgroundColor: ui.controlHover }}
                  style={{
                    height: 27,
                    paddingHorizontal: 11,
                    borderRadius: 7,
                    backgroundColor: ui.accent,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 11, fontWeight: "600", color: ui.onAccent }}>+ Add</Text>
                </Button>
              </View>
            ));
          }}
        </View>
      </View>

      {/* Options & Shortcuts */}
      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          TEXT INPUT OPTIONS
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          <View
            style={{
              minHeight: 44,
              paddingHorizontal: 14,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              borderBottomWidth: 1,
              borderColor: ui.hairline,
            }}
          >
            <View style={{ flexDirection: "column", gap: 1 }}>
              <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>
                Switch Input Source Shortcut
              </Text>
              <Text style={{ fontSize: 11, color: ui.muted }}>
                Global hardware keyboard hotkey handled by deskd
              </Text>
            </View>
            <View
              style={{
                paddingHorizontal: 9,
                paddingVertical: 4,
                borderRadius: 6,
                backgroundColor: ui.surface,
              }}
            >
              <Text style={{ fontSize: 12, fontWeight: "600", color: ui.text }}>Ctrl + Space</Text>
            </View>
          </View>

          <View
            style={{
              minHeight: 46,
              paddingHorizontal: 14,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            <View style={{ flexDirection: "column", gap: 1 }}>
              <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>
                Chinese Full-Width Punctuation
              </Text>
              <Text style={{ fontSize: 11, color: ui.muted }}>
                Convert , . ? ! ; : to ， 。 ？ ！ ； ： when Pinyin is active
              </Text>
            </View>
            <Button
              accessible={true}
              accessibilityLabel="Toggle Chinese Punctuation"
              onPress={toggleFullWidthPunct}
              style={{
                width: 44,
                height: 24,
                borderRadius: 12,
                paddingHorizontal: 2,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: state().fullWidthPunct ? "flex-end" : "flex-start",
                backgroundColor: state().fullWidthPunct ? ui.accent : ui.control,
              }}
            >
              <View
                style={{
                  width: 20,
                  height: 20,
                  borderRadius: 10,
                  backgroundColor: "#FFFFFF",
                }}
              />
            </Button>
          </View>

          <View
            style={{
              minHeight: 54,
              paddingHorizontal: 14,
              paddingVertical: 8,
              borderTopWidth: 1,
              borderTopColor: ui.hairline,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              gap: 12,
            }}
          >
            <View style={{ flex: 1, flexDirection: "column", gap: 1 }}>
              <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>
                On-Screen Soft Keyboard
              </Text>
              <Text style={{ fontSize: 11, color: ui.muted }}>
                {state().hwKeyboardActive
                  ? "External keyboard active · Auto hides on-screen keyboard"
                  : "Auto-show when focusing text inputs without an external keyboard"}
              </Text>
            </View>
            <View
              style={{
                flexDirection: "row",
                gap: 4,
                padding: 3,
                borderRadius: 8,
                backgroundColor: ui.control,
              }}
            >
              {(["auto", "always", "off"] as const).map((m) => {
                const active = state().softKeyboardMode === m;
                const label = m === "auto" ? "Auto" : m === "always" ? "Always" : "Off";
                return (
                  <Button
                    accessible={true}
                    accessibilityLabel={`Soft Keyboard ${label}`}
                    onPress={() => setSoftKeyboard(m)}
                    style={{
                      height: 24,
                      paddingHorizontal: 10,
                      borderRadius: 6,
                      backgroundColor: active ? ui.accent : "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Text
                      style={{
                        fontSize: 11,
                        fontWeight: active ? "600" : "500",
                        color: active ? "#FFFFFF" : ui.text,
                      }}
                    >
                      {label}
                    </Text>
                  </Button>
                );
              })}
            </View>
          </View>
        </View>
      </View>

      {/* Live Typing Sandbox */}
      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 13, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          TEST INPUT SANDBOX (HARDWARE & VIRTUAL KEYBOARD)
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            padding: 12,
            flexDirection: "column",
            gap: 8,
          }}
        >
          <Input
            accessible={true}
            accessibilityLabel="Keyboard Test Input"
            value={testText()}
            onChange={({ value }: { value: string }) => testText.set(value)}
            placeholder="Click here and press Ctrl+Space to type 中文 / 日本語 / 한국어 / Français…"
            style={{
              height: 38,
              borderRadius: 8,
              paddingHorizontal: 12,
              backgroundColor: ui.surface,
              borderWidth: 1,
              borderColor: ui.hairline,
              color: ui.text,
              fontSize: 14,
            }}
          />
          <Text style={{ fontSize: 11, color: ui.muted }}>
            Works identically with physical USB/PS2/VirtIO keyboards and the on-screen Virtual Keyboard.
          </Text>
        </View>
      </View>
    </View>
  );
}
