// Shared Multi-Language Input Source & IME Client + Floating Candidate Popup.
//
// Backed by `/bin/nsh`'s native Rust `ImeManager` (`ewok.ime.*` services +
// `ewok.ime.state` push events). Both the external hardware keyboard (via
// `deskd`'s `DESK_EVT_IME_KEY`) and the on-screen `VirtualKeyboard` share this
// exact reactive state.

import { cleanup, effect, host, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import type { ThemeTokens } from "./theme";

export interface InputSourceInfo {
  id: string;
  language: string;
  name: string;
  englishName: string;
  shortLabel: string;
  kind: "passthrough" | "keymap" | "ime";
  layout: "qwerty" | "azerty" | "qwertz" | "jcuken" | "2bulsik";
  description: string;
}

export interface ImeCandidate {
  index: number;
  label: string;
  text: string;
  hint: string;
}

export interface ImeCursorRect {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface ImeState {
  activeId: string;
  enabledIds: string[];
  active: InputSourceInfo;
  sources: InputSourceInfo[];
  preedit: string;
  cursorBegin: number;
  cursorEnd: number;
  candidates: ImeCandidate[];
  selectedIndex: number;
  page: number;
  hasPrev: boolean;
  hasNext: boolean;
  inputActive: boolean;
  focusedWinId: number;
  hwKeyboardPresent: boolean;
  hwKeyboardActive: boolean;
  softKeyboardMode: "auto" | "always" | "off";
  purpose: string;
  cursorRect: ImeCursorRect;
  fullWidthPunct: boolean;
  shortcut: string;
}

export const DEFAULT_US_SOURCE: InputSourceInfo = {
  id: "en-US",
  language: "en-US",
  name: "U.S.",
  englishName: "English (US)",
  shortLabel: "EN",
  kind: "passthrough",
  layout: "qwerty",
  description: "Standard US QWERTY hardware & touch layout",
};

export const DEFAULT_ZH_SOURCE: InputSourceInfo = {
  id: "zh-CN-pinyin",
  language: "zh-Hans",
  name: "简体拼音",
  englishName: "Chinese, Simplified — Pinyin",
  shortLabel: "拼",
  kind: "ime",
  layout: "qwerty",
  description: "Simplified Chinese Pinyin with phrase segmentation & Chinese punctuation",
};

export const DEFAULT_IME_STATE: ImeState = {
  activeId: "en-US",
  enabledIds: ["en-US", "zh-CN-pinyin"],
  active: DEFAULT_US_SOURCE,
  sources: [DEFAULT_US_SOURCE, DEFAULT_ZH_SOURCE],
  preedit: "",
  cursorBegin: 0,
  cursorEnd: 0,
  candidates: [],
  selectedIndex: 0,
  page: 0,
  hasPrev: false,
  hasNext: false,
  inputActive: false,
  focusedWinId: 0,
  hwKeyboardPresent: false,
  hwKeyboardActive: false,
  softKeyboardMode: "auto",
  purpose: "text",
  cursorRect: { x: 0, y: 0, w: 0, h: 0 },
  fullWidthPunct: true,
  shortcut: "ctrl+space",
};

export const imeState = signal<ImeState>(DEFAULT_IME_STATE);

let imeInitialized = false;

function normalizeState(raw: unknown): ImeState | null {
  if (!raw || typeof raw !== "object") return null;
  const r = raw as Partial<ImeState>;
  if (typeof r.activeId !== "string") return null;
  return {
    activeId: r.activeId,
    enabledIds: Array.isArray(r.enabledIds) ? r.enabledIds : DEFAULT_IME_STATE.enabledIds,
    active: r.active && typeof r.active.id === "string" ? r.active : DEFAULT_US_SOURCE,
    sources: Array.isArray(r.sources) && r.sources.length > 0 ? r.sources : DEFAULT_IME_STATE.sources,
    preedit: typeof r.preedit === "string" ? r.preedit : "",
    cursorBegin: typeof r.cursorBegin === "number" ? r.cursorBegin : 0,
    cursorEnd: typeof r.cursorEnd === "number" ? r.cursorEnd : 0,
    candidates: Array.isArray(r.candidates) ? r.candidates : [],
    selectedIndex: typeof r.selectedIndex === "number" ? r.selectedIndex : 0,
    page: typeof r.page === "number" ? r.page : 0,
    hasPrev: Boolean(r.hasPrev),
    hasNext: Boolean(r.hasNext),
    inputActive: Boolean(r.inputActive),
    focusedWinId: typeof r.focusedWinId === "number" ? r.focusedWinId : 0,
    hwKeyboardPresent: Boolean(r.hwKeyboardPresent),
    hwKeyboardActive: Boolean(r.hwKeyboardActive),
    softKeyboardMode:
      r.softKeyboardMode === "always" || r.softKeyboardMode === "off"
        ? r.softKeyboardMode
        : "auto",
    purpose: typeof r.purpose === "string" ? r.purpose : "text",
    cursorRect:
      r.cursorRect && typeof r.cursorRect.x === "number"
        ? r.cursorRect
        : { x: 0, y: 0, w: 0, h: 0 },
    fullWidthPunct: r.fullWidthPunct !== false,
    shortcut: typeof r.shortcut === "string" ? r.shortcut : "ctrl+space",
  };
}

/** Subscribes to live `ewok.ime.state` events and fetches initial IME state once. */
export function initImeClient(): void {
  if (imeInitialized) return;
  imeInitialized = true;
  host.on("ewok.ime.state", (payload: unknown) => {
    const next = normalizeState(payload);
    if (next) imeState.set(next);
  });
  void host
    .call("ewok.ime.state", {})
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function selectImeSource(id: string): void {
  void host
    .call("ewok.ime.selectSource", { id })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function cycleImeSource(): void {
  void host
    .call("ewok.ime.selectSource", { next: true })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function setImeFullWidthPunct(enabled: boolean): void {
  void host
    .call("ewok.ime.setSources", { fullWidthPunct: enabled })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function setSoftKeyboardMode(mode: "auto" | "always" | "off"): void {
  void host
    .call("ewok.ime.setSources", { softKeyboardMode: mode })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function sendImeKey(keycode: number, modifiers = 0, ascii = 0, ch?: string): void {
  void host
    .call("ewok.ime.key", { keycode, modifiers, ascii, ch })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function pickImeCandidate(index: number): void {
  void host
    .call("ewok.ime.pick", { index })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function pageImeCandidates(delta: number): void {
  void host
    .call("ewok.ime.pick", { delta })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function commitImeRaw(): void {
  void host
    .call("ewok.ime.pick", { raw: true })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

export function resetIme(): void {
  void host
    .call("ewok.ime.pick", { reset: true })
    .then((res: unknown) => {
      const r = res as { state?: unknown } | null;
      const next = normalizeState(r?.state);
      if (next) imeState.set(next);
    })
    .catch(() => {});
}

// ---- Floating Candidate Popup (External Hardware Keyboard) ------------------

export const IME_POPUP_WIN_ID = "ime-candidate-popup";

export interface CandidatePopupProps {
  keyboardOpen: () => boolean;
  displayWidth: () => number;
  displayHeight: () => number;
  tokens: () => ThemeTokens;
}

export function CandidatePopup(props: CandidatePopupProps) {
  initImeClient();

  const visible = () => {
    if (props.keyboardOpen()) return false;
    const st = imeState();
    return st.preedit.length > 0 || st.candidates.length > 0;
  };

  const computePopupBounds = () => {
    const st = imeState();
    const dw = Math.max(320, Math.round(props.displayWidth()));
    const dh = Math.max(320, Math.round(props.displayHeight()));
    const candCount = st.candidates.length;
    const hasCands = candCount > 0;
    const candW = st.candidates.reduce((acc, c) => acc + 34 + Math.max(1, c.text.length) * 16, 0);
    const estW = Math.max(
      200,
      Math.min(
        dw - 24,
        hasCands ? 28 + candW + (st.hasPrev || st.hasNext ? 54 : 0) : 200,
      ),
    );
    const height = hasCands ? 68 : 34;

    const cr = st.cursorRect;
    let x = Math.round((dw - estW) / 2);
    let y = Math.round(dh * 0.62);
    if (cr.x > 0 || cr.y > 0) {
      x = Math.max(8, Math.min(dw - estW - 8, Math.round(cr.x - 10)));
      const belowY = Math.round(cr.y + Math.max(18, cr.h) + 8);
      if (belowY + height + 12 <= dh) {
        y = belowY;
      } else {
        y = Math.max(34, Math.round(cr.y - height - 8));
      }
    }
    return { x, y, width: estW, height };
  };

  let lastKey = "";
  let syncTimer: ReturnType<typeof setTimeout> | null = null;

  const syncBounds = () => {
    if (!visible()) return;
    const b = computePopupBounds();
    const key = `${b.x},${b.y},${b.width},${b.height}`;
    if (key !== lastKey) {
      lastKey = key;
      Window.get(IME_POPUP_WIN_ID)?.setBounds({
        origin: { x: b.x, y: b.y },
        size: { width: b.width, height: b.height },
      });
    }
    const tok = props.tokens();
    const isLight = tok["--is-light"];
    const isPixel = tok["--is-pixel"];
    void host
      .call("ewok.window.setBackdrop", {
        window: IME_POPUP_WIN_ID,
        style: isPixel ? "none" : "acrylic",
        radius: 18,
        tint: isLight ? 0x38f8fafc : 0x3c14161e,
        cornerRadius: 11,
      })
      .catch(() => {});
  };

  cleanup(() => {
    if (syncTimer) {
      clearTimeout(syncTimer);
      syncTimer = null;
    }
  });

  effect(() => {
    const isOpen = visible();
    // Subscribe to reactive changes that affect popup size/position.
    const st = imeState();
    void st.preedit;
    void st.candidates.length;
    void st.cursorRect.x;
    void st.cursorRect.y;
    void props.displayWidth();
    void props.displayHeight();
    if (!isOpen) {
      lastKey = "";
      if (syncTimer) {
        clearTimeout(syncTimer);
        syncTimer = null;
      }
      return;
    }
    syncBounds();
    if (syncTimer) clearTimeout(syncTimer);
    syncTimer = setTimeout(() => {
      syncTimer = null;
      lastKey = "";
      syncBounds();
    }, 20);
  });

  return (
    <Window
      id={IME_POPUP_WIN_ID}
      open={visible()}
      kind="overlay"
      level="screenSaver"
      frame="none"
      pointerEvents="auto"
      defaultPosition={{ x: computePopupBounds().x, y: computePopupBounds().y }}
      defaultSize={{ width: computePopupBounds().width, height: computePopupBounds().height }}
      transparent
      focusable={false}
      movable={false}
      resizable={false}
      minimizable={false}
      maximizable={false}
      closable={false}
      taskbar={false}
      shadow={true}
    >
      <If when={visible()}>
        <View style={{ flex: 1, flexDirection: "column" }}>
          {() => {
            const st = imeState();
            const b = computePopupBounds();
            const tok = props.tokens();
            const isLight = tok["--is-light"];
            const isPixel = tok["--is-pixel"];
            const bg = isPixel
              ? "rgba(4, 24, 9, 0.96)"
              : isLight
                ? "rgba(250, 251, 254, 0.94)"
                : "rgba(28, 31, 39, 0.94)";
            const border = isPixel
              ? "rgba(0, 255, 65, 0.45)"
              : isLight
                ? "rgba(15, 23, 42, 0.14)"
                : "rgba(255, 255, 255, 0.16)";
            const fg = isPixel ? "#00FF41" : isLight ? "#0F172A" : "#F8FAFC";
            const muted = isPixel
              ? "rgba(0, 255, 65, 0.65)"
              : isLight
                ? "rgba(15, 23, 42, 0.56)"
                : "rgba(226, 232, 240, 0.62)";
            const accent = isPixel ? "#00FF41" : tok["--accent"] || "#0A84FF";
            const selFg = isPixel ? "#021006" : "#FFFFFF";
            const div = isPixel
              ? "rgba(0, 255, 65, 0.22)"
              : isLight
                ? "rgba(15, 23, 42, 0.08)"
                : "rgba(255, 255, 255, 0.10)";

            return (
              <View
                accessible={true}
                accessibilityLabel="IME Candidate Popup"
                style={{
                  width: b.width,
                  height: b.height,
                  borderRadius: 11,
                  backgroundColor: bg,
                  borderWidth: 1,
                  borderColor: border,
                  overflow: "hidden",
                  flexDirection: "column",
                }}
              >
                {/* Row 1: active source badge + segmented preedit + paging arrows */}
                <View
                  style={{
                    height: 30,
                    flexDirection: "row",
                    alignItems: "center",
                    paddingHorizontal: 10,
                    gap: 8,
                    borderBottomWidth: st.candidates.length > 0 ? 1 : 0,
                    borderBottomColor: div,
                  }}
                >
                  <View
                    style={{
                      paddingHorizontal: 6,
                      height: 18,
                      borderRadius: 5,
                      backgroundColor: accent,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Text style={{ fontSize: 10, fontWeight: "700", color: selFg }}>
                      {st.active.shortLabel}
                    </Text>
                  </View>
                  <Text
                    numberOfLines={1}
                    style={{ flex: 1, fontSize: 13, fontWeight: "500", color: fg }}
                  >
                    {st.preedit}
                  </Text>
                  {st.hasPrev || st.hasNext ? (
                    <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
                      <View
                        accessible={true}
                        role="button"
                        accessibilityLabel="IME Previous Page"
                        style={{
                          width: 22,
                          height: 20,
                          borderRadius: 5,
                          alignItems: "center",
                          justifyContent: "center",
                          opacity: st.hasPrev ? 1 : 0.35,
                        }}
                        onPress={() => st.hasPrev && pageImeCandidates(-1)}
                      >
                        <Text style={{ fontSize: 12, color: fg }}>‹</Text>
                      </View>
                      <View
                        accessible={true}
                        role="button"
                        accessibilityLabel="IME Next Page"
                        style={{
                          width: 22,
                          height: 20,
                          borderRadius: 5,
                          alignItems: "center",
                          justifyContent: "center",
                          opacity: st.hasNext ? 1 : 0.35,
                        }}
                        onPress={() => st.hasNext && pageImeCandidates(1)}
                      >
                        <Text style={{ fontSize: 12, color: fg }}>›</Text>
                      </View>
                    </View>
                  ) : null}
                </View>

                {/* Row 2: numbered candidate pills */}
                {st.candidates.length > 0 ? (
                  <View
                    style={{
                      flex: 1,
                      flexDirection: "row",
                      alignItems: "center",
                      paddingHorizontal: 6,
                      gap: 4,
                    }}
                  >
                    {st.candidates.map((cand, i) => {
                      const active = i === st.selectedIndex;
                      return (
                        <View
                          accessible={true}
                          role="button"
                          accessibilityLabel={`Candidate ${cand.text}`}
                          style={{
                            flexDirection: "row",
                            alignItems: "center",
                            gap: 4,
                            height: 26,
                            paddingHorizontal: 8,
                            borderRadius: 7,
                            backgroundColor: active ? accent : "transparent",
                          }}
                          onPress={() => pickImeCandidate(cand.index)}
                        >
                          <Text
                            style={{
                              fontSize: 11,
                              fontWeight: "600",
                              color: active ? selFg : muted,
                            }}
                          >
                            {cand.label}
                          </Text>
                          <Text
                            numberOfLines={1}
                            style={{
                              fontSize: 14,
                              fontWeight: active ? "600" : "400",
                              color: active ? selFg : fg,
                            }}
                          >
                            {cand.text}
                          </Text>
                        </View>
                      );
                    })}
                  </View>
                ) : null}
              </View>
            );
          }}
        </View>
      </If>
    </Window>
  );
}
