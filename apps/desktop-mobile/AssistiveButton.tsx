// iOS / iPadOS AssistiveTouch-style draggable floating translucent circular control
// button and quick-action popup menu. Snaps smoothly to the nearest left/right edge
// after dragging and opens its 2x2 menu on whichever side has room.
// Replaces the bottom GestureBar so apps extend full-bleed to the bottom edge
// without colliding with host iPad / iPhone system home indicator bars.

import { cleanup, effect, host, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { shellTokens } from "./shared/shell";
import { STATUS_BAR_H } from "./StatusBar";

function svgUri(body: string, stroke: string): string {
  const svg =
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" ` +
    `stroke="${stroke}" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">${body}</svg>`;
  return `data:image/svg+xml;utf8,${encodeURIComponent(svg)}`;
}

function makeActionGlyphs(stroke: string) {
  return {
    home: svgUri(
      `<path d="M3.5 10.5L12 3.5l8.5 7"/><path d="M6 9.5v9a1.5 1.5 0 0 0 1.5 1.5h9A1.5 1.5 0 0 0 18 18.5v-9"/>`,
      stroke,
    ),
    recents: svgUri(
      `<rect x="4" y="6" width="11" height="12" rx="2.2"/><path d="M9.5 4h8.5a2 2 0 0 1 2 2v10"/>`,
      stroke,
    ),
    control: svgUri(
      `<line x1="4" y1="8" x2="20" y2="8"/><circle cx="9" cy="8" r="2.2" fill="${stroke}"/><line x1="4" y1="16" x2="20" y2="16"/><circle cx="15" cy="16" r="2.2" fill="${stroke}"/>`,
      stroke,
    ),
    back: svgUri(
      `<path d="M15.5 5.5L9 12l6.5 6.5"/>`,
      stroke,
    ),
  };
}

const GLYPHS_LIGHT = makeActionGlyphs("#f8fafc");
const GLYPHS_DARK = makeActionGlyphs("#0f172a");

export interface AssistiveAnchor {
  side: "left" | "right";
  /** Relative vertical position [0, 1] inside the safe vertical travel range. */
  yRatio: number;
}

export const DEFAULT_ASSISTIVE_ANCHOR: AssistiveAnchor = {
  side: "right",
  yRatio: 0.56,
};

function assistiveMetrics(screenW: number, screenH: number) {
  const size = screenW < 640 ? 50 : 54;
  const margin = screenW < 640 ? 10 : 16;
  const minY = STATUS_BAR_H + 12;
  const maxY = Math.max(minY, screenH - size - 16);
  return { size, margin, minY, maxY };
}

export function snapAssistiveAnchor(
  x: number,
  y: number,
  screenW: number,
  screenH: number,
): AssistiveAnchor {
  const { size, minY, maxY } = assistiveMetrics(screenW, screenH);
  const centerX = x + size / 2;
  const side: "left" | "right" = centerX < screenW / 2 ? "left" : "right";
  const span = Math.max(1, maxY - minY);
  const clampedY = Math.max(minY, Math.min(maxY, y));
  const yRatio = Math.max(0, Math.min(1, (clampedY - minY) / span));
  return { side, yRatio };
}

export function computeAssistiveButtonBounds(
  screenW: number,
  screenH: number,
  anchor: AssistiveAnchor = DEFAULT_ASSISTIVE_ANCHOR,
) {
  const { size, margin, minY, maxY } = assistiveMetrics(screenW, screenH);
  const x = anchor.side === "left" ? margin : Math.max(0, screenW - size - margin);
  const y = Math.round(minY + Math.max(0, Math.min(1, anchor.yRatio)) * (maxY - minY));
  return { x, y, width: size, height: size };
}

export function computeAssistiveMenuBounds(
  screenW: number,
  screenH: number,
  anchor: AssistiveAnchor = DEFAULT_ASSISTIVE_ANCHOR,
) {
  const width = 212;
  const height = 212;
  const btn = computeAssistiveButtonBounds(screenW, screenH, anchor);
  const rawX = anchor.side === "left" ? btn.x + btn.width + 12 : btn.x - width - 12;
  const x = Math.max(12, Math.min(screenW - width - 12, rawX));
  const y = Math.max(
    STATUS_BAR_H + 12,
    Math.min(screenH - height - 16, Math.round(btn.y + btn.height / 2 - height / 2)),
  );
  return { x, y, width, height };
}

type PointerCoordsEvent = {
  phase?: string;
  position?: { x: number; y: number };
  pagePosition?: { x: number; y: number };
  touches?: Array<{
    position?: { x: number; y: number };
    pagePosition?: { x: number; y: number };
    pageX?: number;
    pageY?: number;
  }>;
  pageX?: number;
  pageY?: number;
};

function readEventPoint(ev?: PointerCoordsEvent): { x: number; y: number } | null {
  if (!ev) return null;
  if (ev.pagePosition) return ev.pagePosition;
  if (ev.position) return ev.position;
  const t0 = ev.touches?.[0];
  if (t0?.pagePosition) return t0.pagePosition;
  if (t0?.position) return t0.position;
  if (typeof t0?.pageX === "number" && typeof t0?.pageY === "number") {
    return { x: t0.pageX, y: t0.pageY };
  }
  if (typeof ev.pageX === "number" && typeof ev.pageY === "number") {
    return { x: ev.pageX, y: ev.pageY };
  }
  return null;
}

const DRAG_THRESHOLD_PT = 5;

export interface AssistiveButtonProps {
  width: () => number;
  height: () => number;
  anchor: () => AssistiveAnchor;
  menuOpen: () => boolean;
  cancelTick: () => number;
  onToggleMenu: () => void;
  onCloseMenu: () => void;
  onGoHome: () => void;
  onOpenRecents: () => void;
}

export function AssistiveButton(props: AssistiveButtonProps) {
  const hovered = signal(false);
  const pressing = signal(false);

  let holdTimer: ReturnType<typeof setTimeout> | null = null;
  let tapTimer: ReturnType<typeof setTimeout> | null = null;
  let holdFired = false;
  let dragStarted = false;
  let pressStart: { x: number; y: number } | null = null;
  let lastTapMs = 0;

  const clearHold = () => {
    if (holdTimer !== null) {
      clearTimeout(holdTimer);
      holdTimer = null;
    }
  };

  const clearTap = () => {
    if (tapTimer !== null) {
      clearTimeout(tapTimer);
      tapTimer = null;
    }
  };

  const cancelLocal = () => {
    clearHold();
    clearTap();
    pressing.set(false);
    holdFired = false;
    dragStarted = false;
    pressStart = null;
  };

  cleanup(cancelLocal);

  let seenCancelTick = props.cancelTick();
  effect(() => {
    const t = props.cancelTick();
    if (t !== seenCancelTick) {
      seenCancelTick = t;
      hovered.set(false);
      cancelLocal();
    }
  });

  const bounds = () => computeAssistiveButtonBounds(props.width(), props.height(), props.anchor());
  const size = () => bounds().width;
  const active = () => hovered() || pressing() || props.menuOpen();

  const beginDrag = () => {
    if (dragStarted) return;
    dragStarted = true;
    clearHold();
    clearTap();
    lastTapMs = 0;
    pressStart = null;
    if (props.menuOpen()) {
      props.onCloseMenu();
    }
    void host.call("ewok.window.startMove", { window: "mobile-assistive" }).then(() => {
      // deskd owns the pointer until release (and consumes mouse-up), so clear
      // local press visual state right away and ignore any stray release.
      pressing.set(false);
    });
  };

  const onPressDown = (ev?: PointerCoordsEvent) => {
    pressing.set(true);
    holdFired = false;
    dragStarted = false;
    pressStart = readEventPoint(ev);
    clearHold();
    holdTimer = setTimeout(() => {
      holdTimer = null;
      if (dragStarted) return;
      holdFired = true;
      pressing.set(false);
      clearTap();
      props.onGoHome();
    }, 380);
  };

  const maybeStartDragFromEvent = (ev?: PointerCoordsEvent) => {
    if (!pressing() || dragStarted) return;
    const pt = readEventPoint(ev);
    if (!pt) return;
    if (!pressStart) {
      pressStart = pt;
      return;
    }
    const dx = pt.x - pressStart.x;
    const dy = pt.y - pressStart.y;
    if (dx * dx + dy * dy >= DRAG_THRESHOLD_PT * DRAG_THRESHOLD_PT) {
      beginDrag();
    }
  };

  const onPressUp = () => {
    clearHold();
    pressing.set(false);
    pressStart = null;
    if (dragStarted) {
      dragStarted = false;
      return;
    }
    if (holdFired) {
      holdFired = false;
      return;
    }
    const now = Date.now();
    if (now - lastTapMs <= 300) {
      lastTapMs = 0;
      clearTap();
      props.onOpenRecents();
      return;
    }
    lastTapMs = now;
    clearTap();
    // Toggle immediately when closing; short delay only if waiting for possible double-tap.
    if (props.menuOpen()) {
      props.onToggleMenu();
    } else {
      tapTimer = setTimeout(() => {
        tapTimer = null;
        props.onToggleMenu();
      }, 170);
    }
  };

  const onTouch = (ev?: PointerCoordsEvent) => {
    const phase = ev?.phase;
    if (phase === "began" || phase === "down") {
      if (!pressStart) pressStart = readEventPoint(ev);
    } else if (phase === "moved" || phase === "move") {
      maybeStartDragFromEvent(ev);
    } else if (phase === "cancel" || phase === "cancelled") {
      cancelLocal();
    }
  };

  const ringOuter = () => Math.round(size() * 0.70);
  const ringMid = () => Math.round(size() * 0.50);
  const coreDot = () => Math.round(size() * 0.34);

  return (
    <Window
      id="mobile-assistive"
      kind="panel"
      frame="none"
      defaultPosition={{ x: bounds().x, y: bounds().y }}
      defaultSize={{ width: bounds().width, height: bounds().height }}
      transparent
      focusable={false}
      movable={true}
      resizable={false}
      taskbar={false}
      closable={false}
      shadow={false}
    >
      <View
        accessible={true}
        role="button"
        accessibilityLabel="Assistive Control Button"
        accessibilityHint="Drag to reposition, tap for quick controls, double-tap for Recents, or hold to return Home"
        style={{
          width: "100%",
          height: "100%",
          borderRadius: Math.round(size() / 2),
          backgroundColor: active() ? "rgba(22,26,36,0.68)" : "rgba(22,26,36,0.36)",
          borderWidth: 1,
          borderColor: active() ? "rgba(255,255,255,0.40)" : "rgba(255,255,255,0.20)",
          alignItems: "center",
          justifyContent: "center",
        }}
        onMouseEnter={() => hovered.set(true)}
        onMouseMove={maybeStartDragFromEvent}
        onMouseLeave={() => {
          hovered.set(false);
          if (pressing() && !dragStarted) {
            // Fast pointer flick exited the circular button in a single frame:
            // hand off smoothly to compositor interactive move rather than cancelling.
            beginDrag();
          } else if (!dragStarted) {
            cancelLocal();
          }
        }}
        onPressDown={onPressDown}
        onPressUp={onPressUp}
        onTouch={onTouch}
      >
        <View
          style={{
            width: ringOuter(),
            height: ringOuter(),
            borderRadius: Math.round(ringOuter() / 2),
            backgroundColor: active() ? "rgba(255,255,255,0.18)" : "rgba(255,255,255,0.10)",
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <View
            style={{
              width: ringMid(),
              height: ringMid(),
              borderRadius: Math.round(ringMid() / 2),
              backgroundColor: active() ? "rgba(255,255,255,0.32)" : "rgba(255,255,255,0.20)",
              alignItems: "center",
              justifyContent: "center",
            }}
          >
            <View
              style={{
                width: coreDot(),
                height: coreDot(),
                borderRadius: Math.round(coreDot() / 2),
                backgroundColor: active() ? "rgba(255,255,255,0.94)" : "rgba(255,255,255,0.58)",
              }}
            />
          </View>
        </View>
      </View>
    </Window>
  );
}

export interface AssistiveMenuProps {
  open: () => boolean;
  width: () => number;
  height: () => number;
  anchor: () => AssistiveAnchor;
  onClose: () => void;
  onGoHome: () => void;
  onOpenRecents: () => void;
  onOpenShade: () => void;
  onBack: () => void;
}

export function AssistiveMenu(props: AssistiveMenuProps) {
  const isLight = () => shellTokens()["--is-light"];
  const bounds = () => computeAssistiveMenuBounds(props.width(), props.height(), props.anchor());
  const panelBg = () => (isLight() ? "rgba(248,250,252,0.92)" : "rgba(20,24,34,0.88)");
  const tileBg = () => (isLight() ? "rgba(15,23,42,0.08)" : "rgba(255,255,255,0.10)");
  const borderCol = () => (isLight() ? "rgba(15,23,42,0.14)" : "rgba(255,255,255,0.16)");
  const fg = () => (isLight() ? "#0f172a" : "#f8fafc");
  const glyphs = () => (isLight() ? GLYPHS_DARK : GLYPHS_LIGHT);

  const runAction = (fn: () => void) => {
    props.onClose();
    fn();
  };

  const tile = (label: string, icon: () => string, action: () => void) => (
    <View
      accessible={true}
      role="button"
      accessibilityLabel={label}
      style={{
        flex: 1,
        height: 86,
        borderRadius: 18,
        backgroundColor: tileBg(),
        alignItems: "center",
        justifyContent: "center",
        gap: 7,
      }}
      onPress={() => runAction(action)}
    >
      <View
        style={{
          width: 38,
          height: 38,
          borderRadius: 19,
          backgroundColor: isLight() ? "rgba(15,23,42,0.10)" : "rgba(255,255,255,0.14)",
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        <Image src={icon()} style={{ width: 20, height: 20 }} />
      </View>
      <Text numberOfLines={1} style={{ fontSize: 12, fontWeight: "600", color: fg() }}>
        {label}
      </Text>
    </View>
  );

  return (
    <Window
      id="mobile-assistive-menu"
      open={props.open()}
      kind="popup"
      frame="none"
      defaultPosition={{ x: bounds().x, y: bounds().y }}
      defaultSize={{ width: bounds().width, height: bounds().height }}
      transparent
      focusable={true}
      movable={false}
      resizable={false}
      taskbar={false}
      closable={false}
      onOpenChange={({ open }: { open: boolean }) => {
        if (!open) props.onClose();
      }}
    >
      <If when={props.open()}>
      <View
        style={{
          width: "100%",
          height: "100%",
          borderRadius: 28,
          backgroundColor: panelBg(),
          borderWidth: 1,
          borderColor: borderCol(),
          padding: 14,
          gap: 10,
          justifyContent: "center",
        }}
      >
        <View style={{ flexDirection: "row", gap: 10 }}>
          {tile("Home", () => glyphs().home, props.onGoHome)}
          {tile("Recents", () => glyphs().recents, props.onOpenRecents)}
        </View>
        <View style={{ flexDirection: "row", gap: 10 }}>
          {tile("Control", () => glyphs().control, props.onOpenShade)}
          {tile("Back", () => glyphs().back, props.onBack)}
        </View>
      </View>
      </If>
    </Window>
  );
}
