// Mobile Recents / Authentic iOS & iPadOS App Switcher Overlay (POPUP).
//
// Smooth 1:1 finger-tracking horizontal card deck with iOS momentum, snap,
// rubber-band overscroll, vertical swipe-up to close, and crisp tap-to-switch:
//   - Dragging horizontally anywhere (on a card OR between cards) tracks 1:1
//     with rubber-band resistance at both ends and smoothly glides/snaps to the
//     nearest card on release based on both offset and flick velocity.
//   - Mouse wheel / trackpad horizontal or vertical scroll smoothly steps the deck.
//   - Swiping a card upward translates and fades it smoothly, closing the app
//     once past threshold (or on an upward flick); closing the last app returns Home.
//   - Tapping a card switches immediately to that app; tapping empty backdrop
//     returns to the Home Screen.

import { effect, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { AppIconTile } from "./shared/AppIcon";
import { type AppEntry, shellApps, shellTokens, shellWindows, shellWm, type WinInfo } from "./shared/shell";
import { STATUS_BAR_H } from "./StatusBar";

export interface RecentsOverlayProps {
  open: () => boolean;
  width: () => number;
  height: () => number;
  onClose: () => void;
  onGoHome: () => void;
}

export function computeRecentsBounds(displayWidth: number, displayHeight: number) {
  return {
    x: 0,
    y: STATUS_BAR_H + 2,
    width: displayWidth,
    height: Math.max(200, displayHeight - STATUS_BAR_H - 4),
  };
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
  delta?: { x?: number; y?: number };
  deltaX?: number;
  deltaY?: number;
};

function readEventPoint(ev?: PointerCoordsEvent): { x: number; y: number } | null {
  if (!ev) return null;
  if (ev.pagePosition) return ev.pagePosition;
  const t0 = ev.touches?.[0];
  if (t0?.pagePosition) return t0.pagePosition;
  if (typeof t0?.pageX === "number" && typeof t0?.pageY === "number") {
    return { x: t0.pageX, y: t0.pageY };
  }
  if (typeof ev.pageX === "number" && typeof ev.pageY === "number") {
    return { x: ev.pageX, y: ev.pageY };
  }
  if (ev.position) return ev.position;
  if (t0?.position) return t0.position;
  return null;
}

function resolveWindowApp(w: WinInfo): AppEntry | undefined {
  const appLow = (w.app || "").toLowerCase();
  const titleLow = (w.title || "").toLowerCase();
  return shellApps().find(
    (a) =>
      a.id.toLowerCase() === appLow ||
      a.shortId.toLowerCase() === appLow ||
      a.icon.toLowerCase() === appLow ||
      a.name.toLowerCase() === titleLow ||
      a.shortId.toLowerCase() === titleLow,
  );
}

// Per-app subtle preview tint so each card feels like a distinct miniature window.
function appAccentTint(appId: string, isLight: boolean): { top: string; halo: string; bar: string } {
  const key = (appId || "").toLowerCase();
  if (key.includes("terminal") || key.includes("shell")) {
    return isLight
      ? { top: "#1e293b", halo: "rgba(34,197,94,0.18)", bar: "rgba(34,197,94,0.55)" }
      : { top: "#0f172a", halo: "rgba(34,197,94,0.22)", bar: "rgba(34,197,94,0.50)" };
  }
  if (key.includes("music") || key.includes("audio")) {
    return { top: "rgba(244,63,94,0.16)", halo: "rgba(244,63,94,0.22)", bar: "rgba(251,113,133,0.55)" };
  }
  if (key.includes("weather")) {
    return { top: "rgba(56,189,248,0.18)", halo: "rgba(56,189,248,0.24)", bar: "rgba(56,189,248,0.55)" };
  }
  if (key.includes("setting")) {
    return { top: "rgba(148,163,184,0.16)", halo: "rgba(148,163,184,0.22)", bar: "rgba(148,163,184,0.50)" };
  }
  if (key.includes("calc") || key.includes("note") || key.includes("edit")) {
    return { top: "rgba(245,158,11,0.16)", halo: "rgba(245,158,11,0.22)", bar: "rgba(251,191,36,0.55)" };
  }
  if (key.includes("finder") || key.includes("file") || key.includes("browser")) {
    return { top: "rgba(59,130,246,0.18)", halo: "rgba(59,130,246,0.24)", bar: "rgba(96,165,250,0.55)" };
  }
  return { top: "rgba(99,102,241,0.16)", halo: "rgba(99,102,241,0.22)", bar: "rgba(129,140,248,0.52)" };
}

type DragMode = "pending" | "vertical" | "horizontal";

interface DeckDragState {
  win: WinInfo | null;
  startX: number;
  startY: number;
  startDeckX: number;
  lastX: number;
  lastY: number;
  lastTime: number;
  vx: number;
  vy: number;
  dy: number;
  mode: DragMode;
  moved: boolean;
}

const TAP_SLOP_PT = 7;
const AXIS_LOCK_PT = 8;

function easeOutCubic(t: number): number {
  const inv = 1 - Math.max(0, Math.min(1, t));
  return 1 - inv * inv * inv;
}

export function RecentsOverlay(props: RecentsOverlayProps) {
  const isLight = () => shellTokens()["--is-light"];
  const accent = () => shellTokens()["--color-accent"];

  const bounds = () => computeRecentsBounds(props.width(), props.height());
  const isPortrait = () => props.height() >= props.width();

  // Order focused window first so the active app sits front-and-center like iOS.
  const orderedWindows = () => {
    const list = shellWindows();
    if (list.length <= 1) return list;
    const focusedIdx = list.findIndex((w) => w.focused);
    if (focusedIdx <= 0) return list;
    return [list[focusedIdx], ...list.slice(0, focusedIdx), ...list.slice(focusedIdx + 1)];
  };

  // Device-proportioned card geometry (iPhone portrait tall deck vs iPad landscape).
  const cardW = () => {
    const w = props.width();
    if (isPortrait()) {
      return Math.round(Math.min(310, Math.max(220, w * 0.72)));
    }
    return Math.round(Math.min(390, Math.max(280, w * 0.36)));
  };

  const cardH = () => {
    const h = bounds().height;
    const cw = cardW();
    if (isPortrait()) {
      return Math.round(Math.min(h * 0.64, Math.max(280, cw * 1.56)));
    }
    return Math.round(Math.min(h * 0.58, Math.max(220, cw * 0.74)));
  };

  const cardGap = () => (isPortrait() ? 22 : 28);
  const cardStep = () => cardW() + cardGap();
  const dismissThreshold = () => Math.max(68, Math.min(110, Math.round(cardH() * 0.25)));

  // Horizontal carousel offset in pt (0 = card 0 centered, -(i * cardStep) = card i centered).
  const deckX = signal(0);
  const draggedWinId = signal<number | null>(null);
  const dragOffsetY = signal(0);
  const pressedWinId = signal<number | null>(null);

  let drag: DeckDragState | null = null;
  let deckAnimTimer: ReturnType<typeof setInterval> | null = null;
  let cardAnimTimer: ReturnType<typeof setInterval> | null = null;
  let wheelSnapTimer: ReturnType<typeof setTimeout> | null = null;

  const stopDeckAnim = () => {
    if (deckAnimTimer !== null) {
      clearInterval(deckAnimTimer);
      deckAnimTimer = null;
    }
  };

  const stopCardAnim = () => {
    if (cardAnimTimer !== null) {
      clearInterval(cardAnimTimer);
      cardAnimTimer = null;
    }
  };

  const clearWheelSnap = () => {
    if (wheelSnapTimer !== null) {
      clearTimeout(wheelSnapTimer);
      wheelSnapTimer = null;
    }
  };

  const minDeckX = () => {
    const count = orderedWindows().length;
    return count <= 1 ? 0 : -(count - 1) * cardStep();
  };

  const animateDeckTo = (targetX: number, durationMs = 240) => {
    stopDeckAnim();
    const startX = deckX();
    if (Math.abs(targetX - startX) < 0.75) {
      deckX.set(Math.round(targetX));
      return;
    }
    const startTime = Date.now();
    deckAnimTimer = setInterval(() => {
      const elapsed = Date.now() - startTime;
      const t = Math.min(1, elapsed / durationMs);
      const val = startX + (targetX - startX) * easeOutCubic(t);
      deckX.set(Math.round(val));
      if (t >= 1) {
        deckX.set(Math.round(targetX));
        stopDeckAnim();
      }
    }, 16);
  };

  const animateCardSnapBack = () => {
    stopCardAnim();
    const startY = dragOffsetY();
    if (Math.abs(startY) < 1) {
      draggedWinId.set(null);
      dragOffsetY.set(0);
      return;
    }
    const startTime = Date.now();
    cardAnimTimer = setInterval(() => {
      const t = Math.min(1, (Date.now() - startTime) / 180);
      dragOffsetY.set(Math.round(startY * (1 - easeOutCubic(t))));
      if (t >= 1) {
        stopCardAnim();
        draggedWinId.set(null);
        dragOffsetY.set(0);
      }
    }, 16);
  };

  const resetAllDragState = () => {
    stopDeckAnim();
    stopCardAnim();
    clearWheelSnap();
    drag = null;
    draggedWinId.set(null);
    dragOffsetY.set(0);
    pressedWinId.set(null);
  };

  // Reset carousel to focused card (index 0) whenever Recents opens, and clamp when cards close.
  effect(() => {
    if (!props.open()) {
      resetAllDragState();
      deckX.set(0);
      return;
    }
    const minX = minDeckX();
    const cur = deckX();
    if (cur < minX) {
      animateDeckTo(minX, 200);
    } else if (cur > 0) {
      animateDeckTo(0, 200);
    }
  });

  const switchToWindow = (w: WinInfo) => {
    resetAllDragState();
    if (w.state === "minimized") {
      void shellWm.restore(w.id);
    }
    void shellWm.activate(w.id);
    props.onClose();
  };

  const dismissWindow = (w: WinInfo) => {
    const closingLast = shellWindows().length <= 1;
    stopCardAnim();
    drag = null;
    draggedWinId.set(null);
    dragOffsetY.set(0);
    pressedWinId.set(null);
    void shellWm.close(w.id);
    if (closingLast) {
      props.onGoHome();
    }
  };

  const startDrag = (win: WinInfo | null, ev?: PointerCoordsEvent) => {
    // If a touch event bubbled from a card to the outer backdrop in the same frame, keep the card target.
    if (win === null && drag !== null && drag.win !== null && Date.now() - drag.lastTime < 12) {
      return;
    }
    stopDeckAnim();
    stopCardAnim();
    clearWheelSnap();
    const pt = readEventPoint(ev);
    const now = Date.now();
    pressedWinId.set(win ? win.id : null);
    drag = {
      win,
      startX: pt?.x ?? 0,
      startY: pt?.y ?? 0,
      startDeckX: deckX(),
      lastX: pt?.x ?? 0,
      lastY: pt?.y ?? 0,
      lastTime: now,
      vx: 0,
      vy: 0,
      dy: 0,
      mode: "pending",
      moved: false,
    };
    draggedWinId.set(null);
    dragOffsetY.set(0);
  };

  const updateDrag = (ev?: PointerCoordsEvent) => {
    if (!drag) return;
    const pt = readEventPoint(ev);
    if (!pt) return;

    const now = Date.now();
    const dt = Math.max(1, now - drag.lastTime);
    const instVx = (pt.x - drag.lastX) / dt;
    const instVy = (pt.y - drag.lastY) / dt;
    drag.vx = drag.vx * 0.45 + instVx * 0.55;
    drag.vy = drag.vy * 0.45 + instVy * 0.55;
    drag.lastX = pt.x;
    drag.lastY = pt.y;
    drag.lastTime = now;

    const dx = pt.x - drag.startX;
    const dy = pt.y - drag.startY;

    if (Math.abs(dx) >= TAP_SLOP_PT || Math.abs(dy) >= TAP_SLOP_PT) {
      drag.moved = true;
      pressedWinId.set(null);
    }

    if (drag.mode === "pending") {
      if (Math.abs(dx) >= AXIS_LOCK_PT && Math.abs(dx) >= Math.abs(dy) * 0.85) {
        drag.mode = "horizontal";
        draggedWinId.set(null);
        dragOffsetY.set(0);
      } else if (drag.win && dy <= -AXIS_LOCK_PT && Math.abs(dy) > Math.abs(dx) * 1.05) {
        drag.mode = "vertical";
      } else {
        return;
      }
    }

    if (drag.mode === "horizontal") {
      const raw = drag.startDeckX + dx;
      const minX = minDeckX();
      // Authentic iOS rubber-band overscroll damping past either end of the deck.
      const damped =
        raw > 0
          ? Math.round(raw * 0.28)
          : raw < minX
            ? Math.round(minX + (raw - minX) * 0.28)
            : Math.round(raw);
      deckX.set(damped);
      return;
    }

    if (drag.mode === "vertical" && drag.win) {
      const clampedDy = dy > 0 ? Math.round(dy * 0.22) : Math.round(dy);
      drag.dy = clampedDy;
      draggedWinId.set(drag.win.id);
      dragOffsetY.set(clampedDy);
    }
  };

  const snapDeckWithVelocity = (vx: number) => {
    const count = orderedWindows().length;
    if (count <= 1) {
      animateDeckTo(0, 220);
      return;
    }
    const step = cardStep();
    // Project landing point using release velocity so a quick flick glides naturally to the next card.
    const projected = deckX() + vx * 165;
    const rawIdx = Math.round(-projected / step);
    const clampedIdx = Math.max(0, Math.min(count - 1, rawIdx));
    animateDeckTo(-clampedIdx * step, 240);
  };

  const finishDrag = (cancelled = false) => {
    const active = drag;
    if (!active) return;
    drag = null;
    pressedWinId.set(null);

    if (active.mode === "horizontal") {
      snapDeckWithVelocity(cancelled ? 0 : active.vx);
      return;
    }

    if (active.mode === "vertical" && active.win) {
      const flickClose = !cancelled && active.vy < -0.45 && -active.dy > 28;
      const distClose = !cancelled && -active.dy >= dismissThreshold();
      if (flickClose || distClose) {
        dismissWindow(active.win);
      } else {
        animateCardSnapBack();
      }
      return;
    }

    if (!cancelled && !active.moved) {
      if (active.win) {
        switchToWindow(active.win);
      } else {
        // Tapping empty space simply dismisses the Recents overlay without minimizing the current app.
        props.onClose();
      }
    }
  };

  const handleTouch = (win: WinInfo | null, ev?: PointerCoordsEvent) => {
    const phase = ev?.phase;
    if (phase === "start" || phase === "began") {
      startDrag(win, ev);
    } else if (phase === "move" || phase === "moved") {
      updateDrag(ev);
    } else if (phase === "end" || phase === "ended") {
      finishDrag(false);
    } else if (phase === "cancel" || phase === "cancelled") {
      finishDrag(true);
    }
  };

  const handleWheel = (ev?: PointerCoordsEvent) => {
    const count = orderedWindows().length;
    if (count <= 1) return;
    const dx = ev?.delta?.x ?? ev?.deltaX ?? 0;
    const dy = ev?.delta?.y ?? ev?.deltaY ?? 0;
    const primary = Math.abs(dx) >= Math.abs(dy) ? dx : dy;
    if (Math.abs(primary) < 0.5) return;
    stopDeckAnim();
    clearWheelSnap();
    const minX = minDeckX();
    const next = Math.max(minX, Math.min(0, deckX() - primary));
    deckX.set(Math.round(next));
    wheelSnapTimer = setTimeout(() => {
      wheelSnapTimer = null;
      snapDeckWithVelocity(0);
    }, 140);
  };

  const centeredIndex = () => {
    const count = orderedWindows().length;
    if (count <= 1) return 0;
    return Math.max(0, Math.min(count - 1, Math.round(-deckX() / cardStep())));
  };

  const leadingPad = () => Math.max(20, Math.floor((props.width() - cardW()) / 2));

  const cardSurfaceBg = () =>
    isLight() ? "rgba(250,251,254,0.97)" : "rgba(22,27,40,0.97)";
  const cardInnerFg = () => (isLight() ? "#0f172a" : "#f8fafc");
  const cardInnerMuted = () => (isLight() ? "#64748b" : "#94a3b8");
  const cardRestBorder = () =>
    isLight() ? "rgba(255,255,255,0.65)" : "rgba(255,255,255,0.18)";

  return (
    <Window
      id="mobile-recents"
      open={props.open() && shellWindows().length > 0}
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
      <View
        accessible={true}
        accessibilityLabel="App Switcher"
        style={{
          width: "100%",
          height: "100%",
          backgroundColor: isLight() ? "rgba(15,23,42,0.58)" : "rgba(6,9,16,0.78)",
          flexDirection: "column",
          justifyContent: "space-between",
          overflow: "hidden",
        }}
        onPressDown={(ev?: PointerCoordsEvent) => startDrag(null, ev)}
        onMouseMove={(ev?: PointerCoordsEvent) => updateDrag(ev)}
        onPressUp={() => finishDrag(false)}
        onMouseUp={() => finishDrag(false)}
        onTouch={(ev?: PointerCoordsEvent) => handleTouch(null, ev)}
        onWheel={(ev?: PointerCoordsEvent) => handleWheel(ev)}
      >
        {/* Full-bleed horizontal sliding deck */}
        <View
          style={{
            flex: 1,
            width: "100%",
            justifyContent: "center",
            overflow: "hidden",
          }}
        >
          <View
            style={{
              flexDirection: "row",
              alignItems: "center",
              paddingLeft: leadingPad(),
              paddingRight: leadingPad(),
              gap: cardGap(),
              transform: [{ translateX: deckX() }],
            }}
          >
            <Each of={orderedWindows()}>
              {(w, idx) => {
                const isDraggingThis = () => draggedWinId() === w().id;
                const isPressedThis = () => pressedWinId() === w().id;
                const isCentered = () => centeredIndex() === idx();
                const dy = () => (isDraggingThis() ? dragOffsetY() : 0);
                const readyToDismiss = () => isDraggingThis() && -dy() >= dismissThreshold();
                const opacity = () => {
                  if (isDraggingThis()) {
                    const ratio = Math.max(0, -dy()) / Math.max(140, cardH() * 0.82);
                    return Math.max(0.18, Math.min(1, 1 - ratio * 0.82));
                  }
                  if (isPressedThis()) return 0.90;
                  return isCentered() ? 1 : 0.88;
                };
                const tint = () => appAccentTint(w().app || w().title, isLight());
                const iconSize = () => (isPortrait() ? 72 : 68);

                return (
                  <View
                    accessible={true}
                    role="button"
                    accessibilityLabel={`App card ${w().title}`}
                    style={{
                      width: cardW(),
                      flexShrink: 0,
                      flexDirection: "column",
                      gap: 10,
                      opacity: opacity(),
                      transform: [{ translateY: dy() }],
                    }}
                    onPressDown={(ev?: PointerCoordsEvent) => startDrag(w(), ev)}
                    onPressUp={() => finishDrag(false)}
                    onTouch={(ev?: PointerCoordsEvent) => handleTouch(w(), ev)}
                  >
                    {/* iOS-style floating app icon + name header ABOVE the card */}
                    <View
                      style={{
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 9,
                        paddingHorizontal: 6,
                      }}
                    >
                      <AppIconTile
                        icon={resolveWindowApp(w())?.icon ?? w().app}
                        name={resolveWindowApp(w())?.name ?? (w().title || w().app)}
                        iconFile={resolveWindowApp(w())?.iconFile}
                        accent={resolveWindowApp(w())?.accent}
                        size={26}
                        borderRadius={7}
                      />
                      <Text
                        numberOfLines={1}
                        style={{
                          flex: 1,
                          minWidth: 0,
                          fontSize: 14,
                          fontWeight: "600",
                          color: "#f8fafc",
                        }}
                      >
                        {w().title}
                      </Text>
                      <If when={w().focused}>
                        <View
                          style={{
                            width: 7,
                            height: 7,
                            borderRadius: 4,
                            backgroundColor: accent(),
                          }}
                        />
                      </If>
                    </View>

                    {/* Rounded iOS app preview card: swipe left/right to browse, tap to switch, swipe up to close */}
                    <View
                      style={{
                        width: cardW(),
                        height: cardH(),
                        borderRadius: 26,
                        backgroundColor: cardSurfaceBg(),
                        borderWidth: readyToDismiss() ? 2 : isCentered() ? 2 : 1,
                        borderColor: readyToDismiss()
                          ? "rgba(248,113,113,0.85)"
                          : isCentered()
                            ? accent()
                            : cardRestBorder(),
                        boxShadow: "0 16 36 rgba(0, 0, 0, 0.42)",
                        overflow: "hidden",
                        justifyContent: "space-between",
                      }}
                    >
                      {/* Miniature top app bar preview */}
                      <View
                        style={{
                          height: 36,
                          paddingHorizontal: 16,
                          flexDirection: "row",
                          alignItems: "center",
                          justifyContent: "space-between",
                          backgroundColor: tint().top,
                          borderBottomWidth: 1,
                          borderColor: isLight()
                            ? "rgba(15,23,42,0.06)"
                            : "rgba(255,255,255,0.07)",
                        }}
                      >
                        <View
                          style={{
                            width: 34,
                            height: 5,
                            borderRadius: 3,
                            backgroundColor: tint().bar,
                          }}
                        />
                        <View
                          style={{
                            flexDirection: "row",
                            gap: 5,
                            alignItems: "center",
                          }}
                        >
                          <View
                            style={{
                              width: 6,
                              height: 6,
                              borderRadius: 3,
                              backgroundColor: isLight()
                                ? "rgba(15,23,42,0.18)"
                                : "rgba(255,255,255,0.22)",
                            }}
                          />
                          <View
                            style={{
                              width: 6,
                              height: 6,
                              borderRadius: 3,
                              backgroundColor: isLight()
                                ? "rgba(15,23,42,0.18)"
                                : "rgba(255,255,255,0.22)",
                            }}
                          />
                        </View>
                      </View>

                      {/* Center app hero */}
                      <View
                        style={{
                          flex: 1,
                          alignItems: "center",
                          justifyContent: "center",
                          paddingHorizontal: 20,
                          gap: 14,
                        }}
                      >
                        <View
                          style={{
                            width: iconSize() + 26,
                            height: iconSize() + 26,
                            borderRadius: 26,
                            backgroundColor: tint().halo,
                            alignItems: "center",
                            justifyContent: "center",
                          }}
                        >
                          <AppIconTile
                            icon={resolveWindowApp(w())?.icon ?? w().app}
                            name={resolveWindowApp(w())?.name ?? (w().title || w().app)}
                            iconFile={resolveWindowApp(w())?.iconFile}
                            accent={resolveWindowApp(w())?.accent}
                            size={iconSize()}
                            borderRadius={16}
                          />
                        </View>
                        <View style={{ alignItems: "center", gap: 4 }}>
                          <Text
                            numberOfLines={1}
                            style={{
                              fontSize: 16,
                              fontWeight: "700",
                              color: cardInnerFg(),
                            }}
                          >
                            {w().title}
                          </Text>
                          <Text
                            style={{
                              fontSize: 12,
                              fontWeight: "500",
                              color: readyToDismiss() ? "#f87171" : cardInnerMuted(),
                            }}
                          >
                            {readyToDismiss()
                              ? "Release to close"
                              : w().focused
                                ? "Active"
                                : w().state === "minimized"
                                  ? "Background"
                                  : "Running"}
                          </Text>
                        </View>
                      </View>
                    </View>
                  </View>
                );
              }}
            </Each>
          </View>
        </View>

        {/* Bottom page indicator dots + subtle swipe hint */}
        <View
          style={{
            paddingBottom: 16,
            paddingTop: 4,
            alignItems: "center",
            gap: 8,
          }}
        >
          <If when={orderedWindows().length > 1}>
            <View style={{ flexDirection: "row", alignItems: "center", gap: 6 }}>
              <Each of={orderedWindows()}>
                {(_, idx) => (
                  <View
                    style={{
                      width: centeredIndex() === idx() ? 18 : 6,
                      height: 6,
                      borderRadius: 3,
                      backgroundColor:
                        centeredIndex() === idx() ? "#ffffff" : "rgba(255,255,255,0.34)",
                    }}
                  />
                )}
              </Each>
            </View>
          </If>
          <Text
            style={{
              fontSize: 11,
              fontWeight: "500",
              color: "rgba(248,250,252,0.52)",
            }}
          >
            Swipe left or right to browse · Swipe up to close · Tap to switch
          </Text>
        </View>
      </View>
    </Window>
  );
}
