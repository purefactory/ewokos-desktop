// iOS-inspired Desktop Weather Widget for EwokOS (NSH + DESK_WIN_TYPE_WIDGET).
// Modeled after Apple Weather's squircle widget: multi-stop atmospheric skies,
// specular top refraction rim, live rain/snow/starfield particles, click-to-cycle
// weather states, alpha hit-test rounded corners, blank-area dragging, and deskd's
// slim top-centered floating mini-bar with circular close button.

import { cleanup, host, Image, mount, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";

type WeatherId = "sunny" | "rain" | "snow" | "night";

interface WeatherSpec {
  id: WeatherId;
  city: string;
  temp: number;
  condition: string;
  high: number;
  low: number;
  label: string;
  skySvg: string;
  emblemSvg: string;
}

const SVG_SIZE = 340;
const SVG_RADIUS = 68;
const SIZE = 200;
const RADIUS = 40;
const ORDER: WeatherId[] = ["sunny", "rain", "snow", "night"];

const svgUri = (svg: string) => `data:image/svg+xml,${encodeURIComponent(svg)}`;

/** Build a sub-pixel anti-aliased squircle atmospheric sky card via SVG. */
function makeSkySvg(stops: [string, string, string], midLayer: string, glossOpacity: number): string {
  const [c0, c1, c2] = stops;
  return svgUri(
    `<svg xmlns="http://www.w3.org/2000/svg" width="${SVG_SIZE}" height="${SVG_SIZE}" viewBox="0 0 ${SVG_SIZE} ${SVG_SIZE}">` +
      `<defs>` +
      `<clipPath id="card"><rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" rx="${SVG_RADIUS}" ry="${SVG_RADIUS}"/></clipPath>` +
      `<linearGradient id="sky" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0%" stop-color="${c0}"/>` +
      `<stop offset="56%" stop-color="${c1}"/>` +
      `<stop offset="100%" stop-color="${c2}"/>` +
      `</linearGradient>` +
      `<linearGradient id="vignette" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0%" stop-color="#000000" stop-opacity="0.02"/>` +
      `<stop offset="100%" stop-color="#000000" stop-opacity="0.16"/>` +
      `</linearGradient>` +
      `<radialGradient id="spec" cx="28%" cy="12%" r="62%">` +
      `<stop offset="0%" stop-color="#FFFFFF" stop-opacity="${glossOpacity}"/>` +
      `<stop offset="72%" stop-color="#FFFFFF" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<radialGradient id="solarBloom" gradientUnits="userSpaceOnUse" cx="258" cy="54" r="175">` +
      `<stop offset="0%" stop-color="#FFFDE0" stop-opacity="0.58"/>` +
      `<stop offset="28%" stop-color="#FDE68A" stop-opacity="0.28"/>` +
      `<stop offset="62%" stop-color="#FDE047" stop-opacity="0.08"/>` +
      `<stop offset="100%" stop-color="#FDE047" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<radialGradient id="snowGlow" gradientUnits="userSpaceOnUse" cx="242" cy="236" r="130">` +
      `<stop offset="0%" stop-color="#FFFFFF" stop-opacity="0.20"/>` +
      `<stop offset="55%" stop-color="#E0F2FE" stop-opacity="0.08"/>` +
      `<stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<radialGradient id="lunarBloom" gradientUnits="userSpaceOnUse" cx="254" cy="60" r="148">` +
      `<stop offset="0%" stop-color="#DBEAFE" stop-opacity="0.26"/>` +
      `<stop offset="48%" stop-color="#93C5FD" stop-opacity="0.09"/>` +
      `<stop offset="100%" stop-color="#93C5FD" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<linearGradient id="nordicMist" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0%" stop-color="#FFFFFF" stop-opacity="0.24"/>` +
      `<stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>` +
      `</linearGradient>` +
      `<linearGradient id="topRim" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0%" stop-color="#FFFFFF" stop-opacity="0.40"/>` +
      `<stop offset="28%" stop-color="#FFFFFF" stop-opacity="0.16"/>` +
      `<stop offset="100%" stop-color="#FFFFFF" stop-opacity="0.08"/>` +
      `</linearGradient>` +
      `</defs>` +
      `<g clip-path="url(#card)">` +
      `<rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" fill="url(#sky)"/>` +
      midLayer +
      `<rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" fill="url(#spec)"/>` +
      `<rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" fill="url(#vignette)"/>` +
      `</g>` +
      `<rect x="0.75" y="0.75" width="${SVG_SIZE - 1.5}" height="${SVG_SIZE - 1.5}" rx="${SVG_RADIUS - 0.75}" ry="${SVG_RADIUS - 0.75}" fill="none" stroke="url(#topRim)" stroke-width="1.5"/>` +
      `</svg>`,
  );
}

const LOCATION_ARROW_SVG = svgUri(
  `<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24" fill="#FFFFFF">` +
    `<path d="M12 2.5L4.8 19.8l.7.7L12 17.6l6.5 2.9.7-.7L12 2.5z" fill-opacity="0.96"/>` +
    `</svg>`,
);

const EMBLEM_SUNNY = svgUri(
  `<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 24 24" fill="none">` +
    `<circle cx="12" cy="12" r="5.4" fill="#FFD60A"/>` +
    `<g stroke="#FFE566" stroke-width="2" stroke-linecap="round">` +
    `<line x1="12" y1="2.2" x2="12" y2="4.8"/><line x1="12" y1="19.2" x2="12" y2="21.8"/>` +
    `<line x1="2.2" y1="12" x2="4.8" y2="12"/><line x1="19.2" y1="12" x2="21.8" y2="12"/>` +
    `<line x1="5.1" y1="5.1" x2="7" y2="7"/><line x1="17" y1="17" x2="18.9" y2="18.9"/>` +
    `<line x1="18.9" y1="5.1" x2="17" y2="7"/><line x1="7" y1="17" x2="5.1" y2="18.9"/>` +
    `</g></svg>`,
);

const EMBLEM_RAIN = svgUri(
  `<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 24 24" fill="none">` +
    `<path d="M7.2 15.2h9.4a3.6 3.6 0 0 0 .35-7.18A4.8 4.8 0 0 0 7.6 7.4 3.3 3.3 0 0 0 7.2 15.2z" fill="#FFFFFF"/>` +
    `<g stroke="#64D2FF" stroke-width="2" stroke-linecap="round">` +
    `<line x1="8.8" y1="17.8" x2="7.9" y2="20.6"/>` +
    `<line x1="12.6" y1="17.8" x2="11.7" y2="20.6"/>` +
    `<line x1="16.2" y1="17.8" x2="15.3" y2="20.6"/>` +
    `</g></svg>`,
);

const EMBLEM_SNOW = svgUri(
  `<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 24 24" fill="none">` +
    `<path d="M7.2 15.2h9.4a3.6 3.6 0 0 0 .35-7.18A4.8 4.8 0 0 0 7.6 7.4 3.3 3.3 0 0 0 7.2 15.2z" fill="#FFFFFF"/>` +
    `<g fill="#FFFFFF">` +
    `<circle cx="8.8" cy="19" r="1.45"/><circle cx="12.6" cy="20.2" r="1.45"/><circle cx="16.2" cy="19" r="1.45"/>` +
    `</g></svg>`,
);

const EMBLEM_NIGHT = svgUri(
  `<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 24 24" fill="none">` +
    `<path d="M19.8 14.9A7.6 7.6 0 0 1 9.1 4.2a8.2 8.2 0 1 0 10.7 10.7z" fill="#FEF3C7"/>` +
    `<circle cx="17.5" cy="6.4" r="1.15" fill="#E0F2FE" fill-opacity="0.9"/>` +
    `</svg>`,
);

const STATES: Record<WeatherId, WeatherSpec> = {
  sunny: {
    id: "sunny",
    city: "旧金山",
    temp: 21,
    condition: "晴朗",
    high: 21,
    low: 13,
    label: "晴朗",
    skySvg: makeSkySvg(
      ["#1B78E6", "#2468CF", "#14499E"],
      `<rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" fill="url(#solarBloom)"/>`,
      0.14,
    ),
    emblemSvg: EMBLEM_SUNNY,
  },
  rain: {
    id: "rain",
    city: "西雅图",
    temp: 13,
    condition: "降雨",
    high: 15,
    low: 9,
    label: "降雨",
    skySvg: makeSkySvg(
      ["#485B73", "#2F3E52", "#1C2633"],
      `<path d="M-20 108 Q74 56 168 98 T344 86 L344 178 L-20 178 Z" fill="url(#nordicMist)"/>`,
      0.10,
    ),
    emblemSvg: EMBLEM_RAIN,
  },
  snow: {
    id: "snow",
    city: "策马特",
    temp: -2,
    condition: "降雪",
    high: 1,
    low: -7,
    label: "降雪",
    skySvg: makeSkySvg(
      ["#7492B3", "#4D6B8C", "#2C4159"],
      `<rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" fill="url(#snowGlow)"/>` +
        `<path d="M-16 88 Q88 42 192 86 T344 74 L344 166 L-16 166 Z" fill="url(#nordicMist)"/>`,
      0.12,
    ),
    emblemSvg: EMBLEM_SNOW,
  },
  night: {
    id: "night",
    city: "洛杉矶",
    temp: 14,
    condition: "晴夜",
    high: 19,
    low: 11,
    label: "晴夜",
    skySvg: makeSkySvg(
      ["#0C1428", "#090F1D", "#050811"],
      `<rect x="0" y="0" width="${SVG_SIZE}" height="${SVG_SIZE}" fill="url(#lunarBloom)"/>`,
      0.08,
    ),
    emblemSvg: EMBLEM_NIGHT,
  },
};

/** Deterministic pseudo-random helper so particle layouts look balanced on every boot. */
function hash(i: number, salt: number): number {
  const s = Math.sin(i * 127.1 + salt * 311.7) * 43758.5453;
  return s - Math.floor(s);
}

/** Check whether a particle center (x, y) sits cleanly inside the squircle's interior. */
function insideSquircle(x: number, y: number, pad = 10): boolean {
  if (x < pad || y < pad || x > SIZE - pad || y > SIZE - pad) return false;
  const r = RADIUS - pad;
  if (x < RADIUS && y < RADIUS) {
    const dx = RADIUS - x;
    const dy = RADIUS - y;
    return dx * dx + dy * dy <= r * r;
  }
  if (x > SIZE - RADIUS && y < RADIUS) {
    const dx = x - (SIZE - RADIUS);
    const dy = RADIUS - y;
    return dx * dx + dy * dy <= r * r;
  }
  if (x < RADIUS && y > SIZE - RADIUS) {
    const dx = RADIUS - x;
    const dy = y - (SIZE - RADIUS);
    return dx * dx + dy * dy <= r * r;
  }
  if (x > SIZE - RADIUS && y > SIZE - RADIUS) {
    const dx = x - (SIZE - RADIUS);
    const dy = y - (SIZE - RADIUS);
    return dx * dx + dy * dy <= r * r;
  }
  return true;
}

interface RainSeed {
  x0: number;
  y0: number;
  speed: number;
  len: number;
  alpha: number;
}
interface SnowSeed {
  x0: number;
  y0: number;
  speed: number;
  size: number;
  phase: number;
  alpha: number;
}
interface StarSeed {
  x: number;
  y: number;
  size: number;
  phase: number;
  baseAlpha: number;
}

const RAIN_SEEDS: RainSeed[] = Array.from({ length: 24 }, (_, i) => ({
  x0: hash(i, 1) * SIZE,
  y0: hash(i, 2) * SIZE,
  speed: 9.5 + hash(i, 3) * 5.5,
  len: 12 + Math.round(hash(i, 4) * 11),
  alpha: 0.20 + hash(i, 5) * 0.26,
}));

const SNOW_SEEDS: SnowSeed[] = Array.from({ length: 22 }, (_, i) => ({
  x0: hash(i, 11) * SIZE,
  y0: hash(i, 12) * SIZE,
  speed: 1.6 + hash(i, 13) * 2.1,
  size: 2.5 + hash(i, 14) * 3.8,
  phase: hash(i, 15) * Math.PI * 2,
  alpha: 0.34 + hash(i, 16) * 0.46,
}));

const STAR_SEEDS: StarSeed[] = Array.from({ length: 24 }, (_, i) => ({
  x: 18 + hash(i, 21) * (SIZE - 36),
  y: 18 + hash(i, 22) * (SIZE * 0.68),
  size: 1.8 + hash(i, 23) * 2.2,
  phase: hash(i, 24) * Math.PI * 2,
  baseAlpha: 0.35 + hash(i, 25) * 0.60,
})).filter((st) => insideSquircle(st.x, st.y, 12));

function WeatherApp() {
  const activeId = signal<WeatherId>("sunny");
  const tick = signal(0);
  const emblemHover = signal(false);

  // Place cleanly without covering the mobile Home Screen clock or icon grid:
  // on compact phone screens (< 640 pt), center below the app rows and above the Dock;
  // on tablet/desktop screens, anchor in the left margin clear of the centered hero clock.
  const placeForDisplay = (raw: unknown) => {
    const obj = raw as {
      width?: number;
      height?: number;
      display?: { width?: number; height?: number };
    } | null;
    const d = obj?.display ?? obj;
    if (!d || typeof d.width !== "number" || typeof d.height !== "number") return;
    if (d.width < 640) {
      const x = Math.max(12, Math.round((d.width - SIZE) / 2));
      const y = Math.max(400, Math.min(d.height - SIZE - 140, Math.round(d.height * 0.56)));
      Window.get("weather-widget")?.setBounds({
        origin: { x, y },
        size: { width: SIZE, height: SIZE },
      });
    } else {
      Window.get("weather-widget")?.setBounds({
        origin: { x: 44, y: 48 },
        size: { width: SIZE, height: SIZE },
      });
    }
  };
  const offConn = host.on("ewok.connected", placeForDisplay);
  const offDisp = host.on("ewok.display.changed", placeForDisplay);
  void host.call("ewok.display.info", {}).then(placeForDisplay).catch(() => {});
  cleanup(() => {
    offConn();
    offDisp();
  });

  const timer = setInterval(() => {
    if (activeId() !== "sunny") {
      tick.set((tick() + 1) % 100000);
    }
  }, 85);
  cleanup(() => clearInterval(timer));

  const current = () => STATES[activeId()];

  const cycleState = () => {
    const idx = ORDER.indexOf(activeId());
    activeId.set(ORDER[(idx + 1) % ORDER.length]);
  };

  return (
    <Window
      id="weather-widget"
      title="天气"
      level="desktopIcon"
      frame="none"
      transparent={true}
      defaultPosition={{ x: 44, y: 48 }}
      defaultSize={{ width: SIZE, height: SIZE }}
    >
      <View
        style={{
          position: "relative",
          width: SIZE,
          height: SIZE,
          borderRadius: RADIUS,
          overflow: "hidden",
          backgroundColor: "transparent",
        }}
      >
        {/* Layer 1: Sub-pixel anti-aliased squircle sky + solar/lunar bloom + mist + specular rim */}
        <View
          style={{
            position: "absolute",
            left: 0,
            top: 0,
            width: SIZE,
            height: SIZE,
          }}
        >
          {() => <Image src={current().skySvg} style={{ width: SIZE, height: SIZE }} />}
        </View>

        {/* Layer 2: Live atmospheric particles (zero CPU when sunny; clamped strictly inside squircle) */}
        <View
          style={{
            position: "absolute",
            left: 0,
            top: 0,
            width: SIZE,
            height: SIZE,
          }}
        >
          {() => {
            const id = activeId();
            const t = tick();
            if (id === "rain") {
              return RAIN_SEEDS.map((d) => {
                const y = (d.y0 + t * d.speed) % SIZE;
                const x = ((d.x0 - t * 1.9) % SIZE + SIZE) % SIZE;
                if (!insideSquircle(x, y, 12) || !insideSquircle(x, y + d.len, 12)) return null;
                return (
                  <View
                    style={{
                      position: "absolute",
                      left: Math.round(x),
                      top: Math.round(y),
                      width: 2,
                      height: d.len,
                      borderRadius: 1,
                      backgroundColor: "#DBEAFE",
                      opacity: d.alpha,
                    }}
                  />
                );
              });
            }
            if (id === "snow") {
              return SNOW_SEEDS.map((f) => {
                const y = (f.y0 + t * f.speed) % SIZE;
                const x = ((f.x0 + Math.sin(f.phase + t * 0.14) * 9) % SIZE + SIZE) % SIZE;
                if (!insideSquircle(x, y, 12)) return null;
                const sz = Math.round(f.size);
                return (
                  <View
                    style={{
                      position: "absolute",
                      left: Math.round(x),
                      top: Math.round(y),
                      width: sz,
                      height: sz,
                      borderRadius: sz / 2,
                      backgroundColor: "#FFFFFF",
                      opacity: f.alpha,
                    }}
                  />
                );
              });
            }
            if (id === "night") {
              return STAR_SEEDS.map((st) => {
                const op = st.baseAlpha * (0.58 + 0.42 * Math.sin(st.phase + t * 0.22));
                const sz = Math.max(2, Math.round(st.size));
                return (
                  <View
                    style={{
                      position: "absolute",
                      left: Math.round(st.x),
                      top: Math.round(st.y),
                      width: sz,
                      height: sz,
                      borderRadius: sz / 2,
                      backgroundColor: "#E2EEFF",
                      opacity: op,
                    }}
                  />
                );
              });
            }
            return null;
          }}
        </View>

        {/* Layer 3: Apple Weather typography & bottom controls (blank body stays non-interactive for body drag!) */}
        <View
          style={{
            position: "relative",
            width: SIZE,
            height: SIZE,
            paddingHorizontal: 16,
            paddingTop: 14,
            paddingBottom: 14,
            flexDirection: "column",
            justifyContent: "space-between",
          }}
        >
          {/* Top-left: Location + Hero Temperature */}
          <View style={{ flexDirection: "column", alignItems: "flex-start", gap: 2 }}>
            <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
              <Image src={LOCATION_ARROW_SVG} style={{ width: 11, height: 11 }} />
              <Text
                style={{
                  fontSize: 13,
                  fontWeight: "600",
                  color: "#FFFFFFFC",
                  lineHeight: 18,
                }}
              >
                {() => current().city}
              </Text>
            </View>
            <Text
              style={{
                fontSize: 44,
                fontWeight: "300",
                color: "#FFFFFFFC",
                lineHeight: 52,
              }}
            >
              {() => `${current().temp}°`}
            </Text>
          </View>

          {/* Bottom row: Condition + H/L on left, interactive Emblem + subtle 4-scene dots on right */}
          <View
            style={{
              flexDirection: "row",
              alignItems: "flex-end",
              justifyContent: "space-between",
              gap: 6,
            }}
          >
            <View style={{ flexDirection: "column", gap: 2 }}>
              <Text
                style={{
                  fontSize: 12,
                  fontWeight: "600",
                  color: "#FFFFFFFA",
                  lineHeight: 17,
                }}
              >
                {() => current().condition}
              </Text>
              <Text
                style={{
                  fontSize: 10,
                  fontWeight: "500",
                  color: "#FFFFFFCC",
                  lineHeight: 15,
                }}
              >
                {() => `最高 ${current().high}° 最低 ${current().low}°`}
              </Text>
            </View>

            <View style={{ flexDirection: "column", alignItems: "flex-end", gap: 6 }}>
              {/* Click emblem to cycle weather scene */}
              <View
                onPress={cycleState}
                onMouseEnter={() => emblemHover.set(true)}
                onMouseLeave={() => emblemHover.set(false)}
                style={{
                  width: 28,
                  height: 28,
                  borderRadius: 14,
                  alignItems: "center",
                  justifyContent: "center",
                  backgroundColor: emblemHover() ? "#FFFFFF26" : "#FFFFFF12",
                }}
              >
                {() => <Image src={current().emblemSvg} style={{ width: 20, height: 20 }} />}
              </View>

              {/* Compact iOS-style 4-scene pill indicator */}
              <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
                {ORDER.map((id) => (
                  <View
                    onPress={() => activeId.set(id)}
                    style={{
                      width: activeId() === id ? 10 : 4,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: activeId() === id ? "#FFFFFFEB" : "#FFFFFF59",
                    }}
                  />
                ))}
              </View>
            </View>
          </View>
        </View>
      </View>
    </Window>
  );
}

mount(() => <WeatherApp />);
