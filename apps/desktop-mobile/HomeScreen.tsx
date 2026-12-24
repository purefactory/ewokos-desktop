// Authentic iOS / iPadOS SpringBoard Home Screen (Desktop layer).
//
// Features:
//  - Live hero clock & date header
//  - Zero-scrollbar horizontal paged app icon grid (`overflow: hidden` +
//    1:1 finger-tracking horizontal swipe, iOS rubber-band edge resistance,
//    velocity-aware flick & cubic ease-out snap, mouse/trackpad wheel support)
//  - Authentic iOS frosted glass page indicator dots pill above the Dock
//    (tap any dot or scrub across the pill to jump pages smoothly)
//  - Floating translucent bottom Dock with unified AppIconTile (EwokOS + native X apps)

import { cleanup, effect, Image, signal, Text, View } from "nsh";
import { AppIconTile } from "./shared/AppIcon";
import { type AppEntry, shellApps, shellPrefs, shellTokens, shellWindows } from "./shared/shell";
import { isPhotoWallpaper, wallpaperById } from "./shared/wallpapers";

const WIN11_START_ICON = `data:image/svg+xml;utf8,${encodeURIComponent(
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect x="2" y="2" width="9.2" height="9.2" rx="1.4" fill="#60CDFF"/><rect x="12.8" y="2" width="9.2" height="9.2" rx="1.4" fill="#47B5F8"/><rect x="2" y="12.8" width="9.2" height="9.2" rx="1.4" fill="#2A9DF4"/><rect x="12.8" y="12.8" width="9.2" height="9.2" rx="1.4" fill="#0078D4"/></svg>`,
)}`;

function formatHeroTime(d: Date): string {
  return `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`;
}

function formatHeroDate(d: Date): string {
  const days = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
  const months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
  return `${days[d.getDay()]}, ${months[d.getMonth()]} ${d.getDate()}`;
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

function easeOutCubic(t: number): number {
  const inv = 1 - Math.max(0, Math.min(1, t));
  return 1 - inv * inv * inv;
}

interface PagerDragState {
  app: AppEntry | null;
  startX: number;
  startY: number;
  startTrackX: number;
  lastX: number;
  lastTime: number;
  vx: number;
  dragging: boolean;
  moved: boolean;
}

const TAP_SLOP_PT = 8;

export interface HomeScreenProps {
  width: () => number;
  height: () => number;
  topInset: number;
  bottomInset: number;
  onLaunchApp: (app: AppEntry) => void;
}

export function HomeScreen(props: HomeScreenProps) {
  const initialNow = new Date();
  const timeStr = signal(formatHeroTime(initialNow));
  const dateStr = signal(formatHeroDate(initialNow));
  let timer: ReturnType<typeof setTimeout> | null = null;
  let disposed = false;

  const scheduleClock = () => {
    if (disposed) return;
    const now = new Date();
    timeStr.set(formatHeroTime(now));
    dateStr.set(formatHeroDate(now));
    const delayMs =
      now.getFullYear() < 2000
        ? 1_000
        : Math.max(1_000, (60 - now.getSeconds()) * 1_000 - now.getMilliseconds() + 50);
    timer = setTimeout(scheduleClock, delayMs);
  };
  scheduleClock();

  // ---- Responsive iOS / iPadOS geometry ----
  // Covers iPhone Air Portrait (630x1368 @2x and 420x912 @3x),
  // iPhone Air Landscape (1368x630 @2x), iPad Portrait (1032x1376), iPad Landscape (1376x1032).
  const isPhonePortrait = () => props.width() <= 680 && props.height() >= props.width();
  const isNarrowPhone = () => props.width() < 500;
  const isPhoneLandscape = () => props.width() > props.height() && props.height() <= 680;
  const isPadLandscape = () => props.width() >= 1080 && !isPhoneLandscape();
  const isPadPortrait = () => !isPhonePortrait() && !isPhoneLandscape() && !isPadLandscape();

  const cols = () => {
    if (isPhonePortrait()) return 4;
    if (isPhoneLandscape()) return 6;
    if (isPadPortrait()) return 5;
    return 6;
  };

  const rowsPerPage = () => {
    if (isPhonePortrait()) return props.height() >= 1080 ? 5 : 4;
    if (isPhoneLandscape()) return 3;
    if (isPadPortrait()) return 4;
    // iPad high-res landscape (e.g. 2752x2064 @2x = 1376x1032pt):
    // 6x3 = 18 icons per page below the hero clock widget so pages stay airy
    // and use the exact same horizontal SpringBoard pagination + page dots as iPhone.
    return 3;
  };

  const iconsPerPage = () => cols() * rowsPerPage();

  const iconSize = () => {
    if (isNarrowPhone()) return 60;
    if (isPhonePortrait()) return 78;
    if (isPhoneLandscape()) return 54;
    if (isPadPortrait()) return 74;
    return 72;
  };

  const hPad = () => {
    if (isNarrowPhone()) return 20;
    if (isPhonePortrait()) return 38;
    if (isPhoneLandscape()) return 36;
    return 56;
  };

  const colGap = () => {
    if (isNarrowPhone()) return 14;
    if (isPhonePortrait()) return 24;
    if (isPhoneLandscape()) return 18;
    return 28;
  };

  const rowGap = () => {
    if (isNarrowPhone()) return 18;
    if (isPhonePortrait()) return 32;
    if (isPhoneLandscape()) return 12;
    return 30;
  };

  const gridMaxW = () => {
    if (isPhonePortrait()) return 560;
    if (isPhoneLandscape()) return 920;
    if (isPadPortrait()) return 840;
    return 980;
  };

  const screenWidth = () => Math.max(260, props.width());

  const gridWidth = () => Math.max(260, Math.min(screenWidth() - hPad() * 2, gridMaxW()));

  const cellWidth = () =>
    Math.max(64, Math.floor((gridWidth() - (cols() - 1) * colGap()) / cols()));

  const dockApps = () => {
    const all = shellApps();
    const pinned = all.filter((a) => a.pinned);
    const limit = isPhonePortrait()
      ? 4
      : isPhoneLandscape()
        ? 5
        : props.width() >= 1080
          ? 6
          : 5;
    const base = pinned.length > 0 ? pinned : all;
    if (base.length >= limit) return base.slice(0, limit);
    const seen = new Set(base.map((a) => a.id));
    return [...base, ...all.filter((a) => !seen.has(a.id))].slice(0, limit);
  };

  const gridApps = () => {
    const dockIds = new Set(dockApps().map((a) => a.id));
    const rest = shellApps().filter((a) => !dockIds.has(a.id));
    return rest.length > 0 ? rest : shellApps();
  };

  const pages = (): AppEntry[][] => {
    const items = gridApps();
    const perPage = Math.max(1, iconsPerPage());
    if (items.length === 0) return [[]];
    const out: AppEntry[][] = [];
    for (let i = 0; i < items.length; i += perPage) {
      out.push(items.slice(i, i + perPage));
    }
    return out;
  };

  const pageCount = () => pages().length;

  // ---- iOS SpringBoard Horizontal Pager state & physics ----
  const currentPage = signal(0);
  const trackX = signal(0);
  const pressedAppId = signal<string | null>(null);

  let drag: PagerDragState | null = null;
  let animTimer: ReturnType<typeof setInterval> | null = null;
  let wheelCooldownTimer: ReturnType<typeof setTimeout> | null = null;
  let wheelAccum = 0;

  const stopAnim = () => {
    if (animTimer !== null) {
      clearInterval(animTimer);
      animTimer = null;
    }
  };

  const clearWheelCooldown = () => {
    if (wheelCooldownTimer !== null) {
      clearTimeout(wheelCooldownTimer);
      wheelCooldownTimer = null;
    }
  };

  cleanup(() => {
    disposed = true;
    if (timer !== null) {
      clearTimeout(timer);
      timer = null;
    }
    stopAnim();
    clearWheelCooldown();
  });

  const animateTrackTo = (targetX: number, durationMs = 260) => {
    stopAnim();
    const startX = trackX();
    const delta = targetX - startX;
    if (Math.abs(delta) < 1 || durationMs <= 0) {
      trackX.set(Math.round(targetX));
      return;
    }
    const t0 = Date.now();
    animTimer = setInterval(() => {
      const elapsed = Date.now() - t0;
      const p = Math.min(1, elapsed / durationMs);
      trackX.set(Math.round(startX + delta * easeOutCubic(p)));
      if (p >= 1) {
        stopAnim();
        trackX.set(Math.round(targetX));
      }
    }, 16);
  };

  const goToPage = (idx: number, animate = true) => {
    const clamped = Math.max(0, Math.min(pageCount() - 1, idx));
    currentPage.set(clamped);
    const target = -clamped * screenWidth();
    if (animate) {
      animateTrackTo(target, 260);
    } else {
      stopAnim();
      trackX.set(Math.round(target));
    }
  };

  // Re-align track cleanly whenever screen geometry or page count changes (e.g. rotation / resolution switch).
  let prevPageW = -1;
  let prevPageCount = -1;
  effect(() => {
    const pw = screenWidth();
    const cnt = pageCount();
    const clamped = Math.max(0, Math.min(cnt - 1, currentPage()));
    if (clamped !== currentPage()) {
      currentPage.set(clamped);
    }
    if (pw !== prevPageW || cnt !== prevPageCount) {
      prevPageW = pw;
      prevPageCount = cnt;
      if (!drag) {
        stopAnim();
        trackX.set(Math.round(-clamped * pw));
      }
    }
  });

  const minTrackX = () => -Math.max(0, pageCount() - 1) * screenWidth();

  const applyRubberBand = (rawX: number): number => {
    const minX = minTrackX();
    if (rawX > 0) return rawX * 0.28;
    if (rawX < minX) return minX + (rawX - minX) * 0.28;
    return rawX;
  };

  const startDrag = (app: AppEntry | null, ev?: PointerCoordsEvent) => {
    // Preserve icon press target when the same event bubbles to the outer pager container.
    if (app === null && drag !== null && drag.app !== null && Date.now() - drag.lastTime < 16) {
      return;
    }
    stopAnim();
    const pt = readEventPoint(ev);
    const now = Date.now();
    pressedAppId.set(app ? app.id : null);
    drag = {
      app,
      startX: pt?.x ?? 0,
      startY: pt?.y ?? 0,
      startTrackX: trackX(),
      lastX: pt?.x ?? 0,
      lastTime: now,
      vx: 0,
      dragging: false,
      moved: false,
    };
  };

  const updateDrag = (ev?: PointerCoordsEvent) => {
    if (!drag) return;
    const pt = readEventPoint(ev);
    if (!pt) return;

    const now = Date.now();
    const dt = Math.max(1, now - drag.lastTime);
    const instVx = (pt.x - drag.lastX) / dt;
    drag.vx = drag.vx * 0.45 + instVx * 0.55;
    drag.lastX = pt.x;
    drag.lastTime = now;

    const dx = pt.x - drag.startX;
    const dy = pt.y - drag.startY;

    if (!drag.moved && (Math.abs(dx) >= TAP_SLOP_PT || Math.abs(dy) >= TAP_SLOP_PT)) {
      drag.moved = true;
      pressedAppId.set(null);
    }

    if (!drag.dragging && Math.abs(dx) >= TAP_SLOP_PT && Math.abs(dx) >= Math.abs(dy) * 0.75) {
      drag.dragging = true;
      pressedAppId.set(null);
    }

    if (drag.dragging) {
      trackX.set(Math.round(applyRubberBand(drag.startTrackX + dx)));
    }
  };

  const finishDrag = (cancelled = false) => {
    const active = drag;
    if (!active) return;
    drag = null;
    pressedAppId.set(null);

    if (active.dragging) {
      const pw = screenWidth();
      const cur = currentPage();
      const dx = active.lastX - active.startX;
      let target = cur;

      if (!cancelled && pageCount() > 1) {
        if (active.vx < -0.32) {
          target = cur + 1;
        } else if (active.vx > 0.32) {
          target = cur - 1;
        } else if (dx < -pw * 0.28) {
          target = cur + 1;
        } else if (dx > pw * 0.28) {
          target = cur - 1;
        }
      }
      goToPage(target, true);
      return;
    }

    if (!cancelled && !active.moved && active.app) {
      props.onLaunchApp(active.app);
    }
  };

  const handleTouch = (app: AppEntry | null, ev?: PointerCoordsEvent) => {
    const phase = ev?.phase;
    if (phase === "start" || phase === "began") {
      startDrag(app, ev);
    } else if (phase === "move" || phase === "moved") {
      updateDrag(ev);
    } else if (phase === "end" || phase === "ended") {
      finishDrag(false);
    } else if (phase === "cancel" || phase === "cancelled") {
      finishDrag(true);
    }
  };

  const handleWheel = (ev?: PointerCoordsEvent) => {
    if (pageCount() <= 1) return;
    const dx = ev?.delta?.x ?? ev?.deltaX ?? 0;
    const dy = ev?.delta?.y ?? ev?.deltaY ?? 0;
    const primary = Math.abs(dx) >= Math.abs(dy) ? dx : dy;
    if (Math.abs(primary) < 0.5) return;
    wheelAccum += primary;
    if (Math.abs(wheelAccum) >= 24) {
      const step = wheelAccum > 0 ? 1 : -1;
      wheelAccum = 0;
      goToPage(currentPage() + step, true);
    }
    clearWheelCooldown();
    wheelCooldownTimer = setTimeout(() => {
      wheelCooldownTimer = null;
      wheelAccum = 0;
    }, 180);
  };

  // Interactive iOS page-dots pill scrubbing (tap a dot or drag horizontally across the pill).
  let dotsPillBounds: { x: number; width: number } | null = null;
  let scrubbingDots = false;

  const scrubDotsAt = (ev?: PointerCoordsEvent) => {
    const count = pageCount();
    if (count <= 1 || !dotsPillBounds || dotsPillBounds.width <= 0) return;
    const pt = readEventPoint(ev);
    if (!pt) return;
    const rel = Math.max(0, Math.min(1, (pt.x - dotsPillBounds.x) / dotsPillBounds.width));
    const idx = Math.min(count - 1, Math.floor(rel * count));
    if (idx !== currentPage()) {
      goToPage(idx, true);
    }
  };

  const isRunning = (app: AppEntry) =>
    shellWindows().some(
      (w) =>
        w.app.toLowerCase() === app.shortId.toLowerCase() ||
        w.app.toLowerCase() === app.id.toLowerCase(),
    );

  // ---- Theme & Wallpaper palette ----
  const isFluent = () => shellTokens()["--ui-style"] === "fluent";
  const dockIsLight = () => {
    const ds = shellPrefs().dockStyle;
    if (ds === "light") return true;
    if (ds === "dark") return false;
    return shellTokens()["--is-light"];
  };
  const dockBg = () =>
    isFluent()
      ? dockIsLight()
        ? "rgba(243,243,243,0.92)"
        : "rgba(32,32,32,0.92)"
      : dockIsLight()
        ? "rgba(255,255,255,0.38)"
        : "rgba(255,255,255,0.16)";
  const dockBorder = () =>
    isFluent()
      ? dockIsLight()
        ? "rgba(0,0,0,0.10)"
        : "rgba(255,255,255,0.12)"
      : dockIsLight()
        ? "rgba(255,255,255,0.55)"
        : "rgba(255,255,255,0.24)";
  const tileRadius = () =>
    isFluent() ? 10 : isPhonePortrait() && !isNarrowPhone() ? 18 : 16;

  const isPhoto = () => isPhotoWallpaper(shellPrefs().wallpaperPreset);
  const activeWallpaper = () => wallpaperById(shellPrefs().wallpaperPreset);
  const isLightBackdrop = () => Boolean(activeWallpaper()?.isLight);
  const heroColor = () => (isLightBackdrop() ? "#0f172a" : "#ffffff");
  const dateColor = () => (isLightBackdrop() ? "rgba(15,23,42,0.72)" : "rgba(241,245,249,0.88)");
  const labelColor = () => (isLightBackdrop() ? "#0f172a" : "#f8fafc");
  const pillBg = () => (isLightBackdrop() ? "rgba(15,23,42,0.14)" : "rgba(255,255,255,0.20)");
  const pillBorder = () => (isLightBackdrop() ? "rgba(15,23,42,0.08)" : "rgba(255,255,255,0.16)");
  const dotActiveColor = () => (isLightBackdrop() ? "#0f172a" : "#ffffff");
  const dotIdleColor = () => (isLightBackdrop() ? "rgba(15,23,42,0.30)" : "rgba(255,255,255,0.42)");
  const dotSize = () => (isNarrowPhone() ? 7 : 8);

  const backdropBg = () => (isPhoto() ? "transparent" : (activeWallpaper()?.top ?? "#090d16"));
  const backdropGrad = () => {
    if (isPhoto()) return undefined;
    const wp = activeWallpaper();
    if (!wp) return undefined;
    return `linear-gradient(180deg, ${wp.top}, ${wp.bot})`;
  };

  const dockIconSize = () => {
    if (isNarrowPhone()) return 60;
    if (isPhonePortrait()) return 72;
    if (isPhoneLandscape()) return 54;
    return 66;
  };

  return (
    <View
      style={{
        width: "100%",
        height: "100%",
        backgroundColor: backdropBg(),
        backgroundImage: backdropGrad(),
        paddingTop: props.topInset + (isPhoneLandscape() ? 6 : isPhonePortrait() ? 18 : 16),
        paddingBottom: props.bottomInset + (isPhoneLandscape() ? 8 : isPhonePortrait() ? 20 : 18),
        justifyContent: "space-between",
        alignItems: "center",
      }}
    >
      {/* Hero clock & date header */}
      <View
        style={{
          width: gridWidth(),
          alignItems: "center",
          paddingVertical: isPhoneLandscape() ? 4 : isPhonePortrait() ? 14 : 12,
          gap: isPhoneLandscape() ? 2 : 4,
        }}
      >
        <Text
          style={{
            fontSize: isPhoneLandscape() ? 36 : isNarrowPhone() ? 50 : isPhonePortrait() ? 68 : 62,
            fontWeight: "700",
            color: heroColor(),
          }}
        >
          {timeStr()}
        </Text>
        <Text
          style={{
            fontSize: isPhonePortrait() && !isNarrowPhone() ? 18 : isPhoneLandscape() ? 14 : 16,
            fontWeight: "500",
            color: dateColor(),
          }}
        >
          {dateStr()}
        </Text>
      </View>

      {/* Authentic iOS Horizontal Paged App Icon SpringBoard (full-bleed edge-to-edge swipe, zero scrollbars) */}
      <View
        accessible={true}
        accessibilityLabel="Home Screen Pages"
        style={{
          width: screenWidth(),
          flex: 1,
          overflow: "hidden",
        }}
        onPressDown={(ev?: PointerCoordsEvent) => startDrag(null, ev)}
        onMouseMove={(ev?: PointerCoordsEvent) => updateDrag(ev)}
        onPressUp={() => finishDrag(false)}
        onMouseUp={() => finishDrag(false)}
        onTouch={(ev?: PointerCoordsEvent) => handleTouch(null, ev)}
        onWheel={(ev?: PointerCoordsEvent) => handleWheel(ev)}
      >
        <View
          style={{
            width: pageCount() * screenWidth(),
            height: "100%",
            flexDirection: "row",
            transform: [{ translateX: trackX() }],
          }}
        >
          <Each of={pages()}>
            {(page) => (
              <View
                style={{
                  width: screenWidth(),
                  height: "100%",
                  flexShrink: 0,
                  alignItems: "center",
                  paddingTop: isPhoneLandscape() ? 8 : isPhonePortrait() ? 18 : 12,
                }}
              >
                <View
                  style={{
                    width: gridWidth(),
                    flexDirection: "row",
                    flexWrap: "wrap",
                    alignContent: "flex-start",
                    justifyContent: "flex-start",
                    columnGap: colGap(),
                    rowGap: rowGap(),
                  }}
                >
                  <Each of={page()}>
                    {(app) => (
                      <View
                        accessible={true}
                        role="button"
                        accessibilityLabel={`Open ${app().name}`}
                        style={{
                          width: cellWidth(),
                          alignItems: "center",
                          gap: isPhonePortrait() && !isNarrowPhone() ? 7 : 5,
                          paddingVertical: 2,
                          opacity: pressedAppId() === app().id ? 0.72 : 1,
                        }}
                        onPressDown={(ev?: PointerCoordsEvent) => startDrag(app(), ev)}
                        onPressUp={() => finishDrag(false)}
                        onTouch={(ev?: PointerCoordsEvent) => handleTouch(app(), ev)}
                      >
                        <AppIconTile
                          icon={app().icon}
                          name={app().name}
                          iconFile={app().iconFile}
                          accent={app().accent}
                          size={iconSize()}
                          borderRadius={tileRadius()}
                        />
                        <Text
                          numberOfLines={1}
                          style={{
                            fontSize: isPhonePortrait() && !isNarrowPhone() ? 13 : 12,
                            fontWeight: "600",
                            color: labelColor(),
                          }}
                        >
                          {app().name}
                        </Text>
                        <View
                          style={{
                            width: isFluent() ? 14 : 5,
                            height: isFluent() ? 3 : 5,
                            borderRadius: isFluent() ? 2 : 3,
                            backgroundColor: isRunning(app())
                              ? isFluent()
                                ? shellTokens()["--color-accent"]
                                : heroColor()
                              : "rgba(0,0,0,0)",
                          }}
                        />
                      </View>
                    )}
                  </Each>
                </View>
              </View>
            )}
          </Each>
        </View>
      </View>

      {/* Authentic iOS Frosted Page Indicator Dots Pill */}
      <If when={pageCount() > 1}>
        <View
          accessible={true}
          accessibilityLabel={`Page ${currentPage() + 1} of ${pageCount()}`}
          onLayout={(e: { bounds: { origin: { x: number }; size: { width: number } } }) => {
            dotsPillBounds = { x: e.bounds.origin.x, width: e.bounds.size.width };
          }}
          onPressDown={(ev?: PointerCoordsEvent) => {
            scrubbingDots = true;
            scrubDotsAt(ev);
          }}
          onMouseMove={(ev?: PointerCoordsEvent) => {
            if (scrubbingDots) scrubDotsAt(ev);
          }}
          onPressUp={() => {
            scrubbingDots = false;
          }}
          onMouseUp={() => {
            scrubbingDots = false;
          }}
          onTouch={(ev?: PointerCoordsEvent) => {
            const phase = ev?.phase;
            if (phase === "start" || phase === "began") {
              scrubbingDots = true;
              scrubDotsAt(ev);
            } else if (phase === "move" || phase === "moved") {
              if (scrubbingDots) scrubDotsAt(ev);
            } else if (
              phase === "end" ||
              phase === "ended" ||
              phase === "cancel" ||
              phase === "cancelled"
            ) {
              scrubbingDots = false;
            }
          }}
          style={{
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "center",
            gap: isNarrowPhone() ? 7 : 8,
            paddingHorizontal: isNarrowPhone() ? 12 : 14,
            paddingVertical: isNarrowPhone() ? 7 : 8,
            marginBottom: isPhoneLandscape() ? 8 : 14,
            borderRadius: isFluent() ? 6 : 14,
            backgroundColor: isFluent() ? "rgba(32,32,32,0.78)" : pillBg(),
            borderWidth: 1,
            borderColor: isFluent() ? "rgba(255,255,255,0.12)" : pillBorder(),
          }}
        >
          <Each of={pages()}>
            {(_page, idx) => (
              <View
                accessible={true}
                role="button"
                accessibilityLabel={`Go to page ${idx() + 1}`}
                onPress={() => goToPage(idx(), true)}
                style={{
                  width: isFluent()
                    ? currentPage() === idx()
                      ? 18
                      : 6
                    : dotSize(),
                  height: isFluent() ? 5 : dotSize(),
                  borderRadius: isFluent() ? 3 : dotSize() / 2,
                  backgroundColor:
                    currentPage() === idx()
                      ? isFluent()
                        ? shellTokens()["--color-accent"]
                        : dotActiveColor()
                      : dotIdleColor(),
                }}
              />
            )}
          </Each>
        </View>
      </If>

      {/* Bottom Dock (iOS/iPadOS Floating Glass Dock OR Windows 11 Mica Touch Taskbar) */}
      <View
        style={{
          flexDirection: "row",
          alignItems: "center",
          justifyContent: "center",
          gap: isFluent()
            ? isNarrowPhone()
              ? 12
              : 18
            : isNarrowPhone()
              ? 18
              : isPhonePortrait()
                ? 24
                : 26,
          paddingHorizontal: isFluent()
            ? isNarrowPhone()
              ? 14
              : 20
            : isNarrowPhone()
              ? 20
              : isPhonePortrait()
                ? 28
                : 28,
          paddingVertical: isFluent()
            ? isPhoneLandscape()
              ? 8
              : 11
            : isPhoneLandscape()
              ? 11
              : 14,
          borderRadius: isFluent()
            ? 10
            : isPhonePortrait() && !isNarrowPhone()
              ? 32
              : 28,
          backgroundColor: dockBg(),
          borderWidth: 1,
          borderColor: dockBorder(),
        }}
      >
        <If when={isFluent()}>
          <View
            accessible={true}
            role="button"
            accessibilityLabel="Start — Switch App Pages"
            hoverStyle={{ backgroundColor: "rgba(255,255,255,0.12)" }}
            style={{
              width: dockIconSize() - 6,
              height: dockIconSize() - 6,
              borderRadius: 8,
              backgroundColor: "rgba(255,255,255,0.06)",
              alignItems: "center",
              justifyContent: "center",
            }}
            onPress={() => {
              const total = pageCount();
              if (total > 1) {
                goToPage((currentPage() + 1) % total, true);
              }
            }}
          >
            <Image
              src={WIN11_START_ICON}
              style={{
                width: Math.round((dockIconSize() - 6) * 0.56),
                height: Math.round((dockIconSize() - 6) * 0.56),
              }}
            />
          </View>
        </If>
        <Each of={dockApps()}>
          {(app) => (
            <View
              accessible={true}
              role="button"
              accessibilityLabel={`Open ${app().name}`}
              style={{
                position: "relative",
                alignItems: "center",
                justifyContent: "center",
              }}
              onPress={() => props.onLaunchApp(app())}
            >
              <AppIconTile
                icon={app().icon}
                name={app().name}
                iconFile={app().iconFile}
                accent={app().accent}
                size={isFluent() ? dockIconSize() - 6 : dockIconSize()}
                borderRadius={tileRadius()}
              />
              {() =>
                isRunning(app()) ? (
                  <View
                    style={{
                      position: "absolute",
                      bottom: isFluent() ? -7 : -9,
                      width: isFluent() ? 16 : 5,
                      height: isFluent() ? 3 : 5,
                      borderRadius: isFluent() ? 2 : 3,
                      backgroundColor: shellTokens()["--color-accent"],
                    }}
                  />
                ) : null
              }
            </View>
          )}
        </Each>
      </View>
    </View>
  );
}
