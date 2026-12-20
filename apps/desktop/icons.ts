// EwokOS original vector identity: custom geometric system emblem,
// unified 64-point squircle app icons, and crisp monochrome status glyphs.

const uri = (svg: string) => `data:image/svg+xml,${encodeURIComponent(svg)}`;

function tile(defs: string, body: string): string {
  return uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64"><defs>${defs}` +
      `<linearGradient id="gloss" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0" stop-color="#ffffff" stop-opacity=".22"/>` +
      `<stop offset=".45" stop-color="#ffffff" stop-opacity=".03"/>` +
      `<stop offset="1" stop-color="#000000" stop-opacity=".14"/>` +
      `</linearGradient></defs>` +
      `<rect x="2" y="2" width="60" height="60" rx="15" fill="url(#bg)"/>` +
      `<rect x="2" y="2" width="60" height="60" rx="15" fill="url(#gloss)"/>` +
      `${body}` +
      `<rect x="2.5" y="2.5" width="59" height="59" rx="14.5" fill="none" stroke="#ffffff" stroke-opacity=".22"/></svg>`,
  );
}

const diag = (tl: string, br: string) =>
  `<linearGradient id="bg" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="${tl}"/><stop offset="1" stop-color="${br}"/></linearGradient>`;

function glyph(body: string, viewBox = "0 0 24 24"): string {
  return uri(`<svg xmlns="http://www.w3.org/2000/svg" viewBox="${viewBox}" fill="none">${body}</svg>`);
}

export const APP_ICONS: Record<string, string> = {
  // Original layered glass folder emblem (no OS smile-face)
  finder: tile(
    diag("#0EA5E9", "#1D4ED8"),
    `<path d="M13 21a4 4 0 0 1 4-4h10.5l4.2 4.5H47a4 4 0 0 1 4 4v18.5a4 4 0 0 1-4 4H17a4 4 0 0 1-4-4V21z" fill="#ffffff" fill-opacity=".24" stroke="#ffffff" stroke-opacity=".55" stroke-width="1.6"/>` +
      `<rect x="13" y="25.5" width="38" height="22.5" rx="4.5" fill="#ffffff" fill-opacity=".92"/>` +
      `<rect x="18" y="31.5" width="16" height="3.2" rx="1.6" fill="#0284C7"/>` +
      `<rect x="18" y="37.5" width="25" height="2.8" rx="1.4" fill="#93C5FD"/>` +
      `<circle cx="44" cy="33" r="3" fill="#0EA5E9"/>`,
  ),
  // Original EwokOS 4-point orbital starburst emblem
  hello: tile(
    diag("#F59E0B", "#EA580C"),
    `<circle cx="32" cy="32" r="18" fill="none" stroke="#ffffff" stroke-opacity=".35" stroke-width="2.4" stroke-dasharray="6 4"/>` +
      `<path d="M32 13l4.6 14.4L51 32l-14.4 4.6L32 51l-4.6-14.4L13 32l14.4-4.6z" fill="#ffffff"/>` +
      `<circle cx="32" cy="32" r="4" fill="#EA580C"/>`,
  ),
  // Original telemetry gauge & live performance bars
  taskmgr: tile(
    diag("#10B981", "#0F766E"),
    `<path d="M16 42a18 18 0 1 1 32 0" fill="none" stroke="#ffffff" stroke-opacity=".4" stroke-width="4" stroke-linecap="round"/>` +
      `<path d="M16 42a18 18 0 0 1 25.5-21.5" fill="none" stroke="#A7F3D0" stroke-width="4" stroke-linecap="round"/>` +
      `<rect x="21" y="36" width="4.5" height="10" rx="2.2" fill="#ffffff"/>` +
      `<rect x="29.5" y="29" width="4.5" height="17" rx="2.2" fill="#ffffff"/>` +
      `<rect x="38" y="23" width="4.5" height="23" rx="2.2" fill="#A7F3D0"/>`,
  ),
  // Original symmetric 5-band acoustic equalizer & sonic ring
  music: tile(
    diag("#F43F5E", "#7C3AED"),
    `<circle cx="32" cy="32" r="20" fill="#ffffff" fill-opacity=".14" stroke="#ffffff" stroke-opacity=".45" stroke-width="2"/>` +
      `<rect x="17" y="27" width="4" height="10" rx="2" fill="#ffffff" fill-opacity=".85"/>` +
      `<rect x="23.5" y="21" width="4" height="22" rx="2" fill="#ffffff"/>` +
      `<rect x="30" y="16" width="4" height="32" rx="2" fill="#FDE047"/>` +
      `<rect x="36.5" y="21" width="4" height="22" rx="2" fill="#ffffff"/>` +
      `<rect x="43" y="27" width="4" height="10" rx="2" fill="#ffffff" fill-opacity=".85"/>`,
  ),
  // Original cinema lens frame with film sprocket accents & faceted play prism
  video: tile(
    diag("#2563EB", "#06B6D4"),
    `<rect x="12" y="16" width="40" height="32" rx="7" fill="#ffffff" fill-opacity=".18" stroke="#ffffff" stroke-width="2.6"/>` +
      `<rect x="17" y="19.5" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="25" y="19.5" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="34.5" y="19.5" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="42.5" y="19.5" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="17" y="42.1" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="25" y="42.1" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="34.5" y="42.1" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<rect x="42.5" y="42.1" width="4.5" height="2.4" rx="1" fill="#ffffff" fill-opacity=".75"/>` +
      `<polygon points="27,25.2 40.5,32 27,38.8" fill="#ffffff"/>`,
  ),
  // Original faceted isometric 3D prism crystal
  studio3d: tile(
    diag("#8B5CF6", "#2563EB"),
    `<polygon points="32,12 49,22 32,32 15,22" fill="#ffffff" fill-opacity=".88"/>` +
      `<polygon points="15,22 32,32 32,52 15,42" fill="#ffffff" fill-opacity=".35"/>` +
      `<polygon points="49,22 32,32 32,52 49,42" fill="#38BDF8" fill-opacity=".55"/>` +
      `<polygon points="32,12 49,22 49,42 32,52 15,42 15,22" fill="none" stroke="#ffffff" stroke-width="2.4" stroke-linejoin="round"/>` +
      `<path d="M32 32v20M32 32l17-10M32 32L15 22" stroke="#ffffff" stroke-width="2" stroke-opacity=".8"/>` +
      `<circle cx="32" cy="32" r="3" fill="#ffffff"/>`,
  ),
  // Original precision anodized slate gear & dial emblem for System Settings
  settings: tile(
    diag("#64748B", "#334155"),
    `<circle cx="32" cy="32" r="19" fill="#0F172A" fill-opacity=".28" stroke="#ffffff" stroke-opacity=".35" stroke-width="1.6"/>` +
      `<g fill="#F8FAFC">` +
      `<rect x="29.2" y="11" width="5.6" height="8" rx="2.2"/>` +
      `<rect x="29.2" y="45" width="5.6" height="8" rx="2.2"/>` +
      `<rect x="11" y="29.2" width="8" height="5.6" rx="2.2"/>` +
      `<rect x="45" y="29.2" width="8" height="5.6" rx="2.2"/>` +
      `<rect x="29.2" y="11" width="5.6" height="8" rx="2.2" transform="rotate(45 32 32)"/>` +
      `<rect x="29.2" y="45" width="5.6" height="8" rx="2.2" transform="rotate(45 32 32)"/>` +
      `<rect x="11" y="29.2" width="8" height="5.6" rx="2.2" transform="rotate(45 32 32)"/>` +
      `<rect x="45" y="29.2" width="8" height="5.6" rx="2.2" transform="rotate(45 32 32)"/>` +
      `</g>` +
      `<circle cx="32" cy="32" r="12.5" fill="#F1F5F9"/>` +
      `<circle cx="32" cy="32" r="7.5" fill="#334155"/>` +
      `<circle cx="32" cy="32" r="3.4" fill="#38BDF8"/>`,
  ),
  terminal: tile(
    diag("#334155", "#0F172A"),
    `<path d="M16 23l10 9-10 9" stroke="#38BDF8" stroke-width="4" fill="none" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<path d="M31 41h17" stroke="#E2E8F0" stroke-width="4" stroke-linecap="round"/>`,
  ),
  demo: tile(
    diag("#6366F1", "#4338CA"),
    `<rect x="14" y="17" width="36" height="26" rx="5" fill="none" stroke="#ffffff" stroke-width="3.2"/>` +
      `<path d="M14 25h36" stroke="#ffffff" stroke-width="3"/><path d="M24 49h16" stroke="#ffffff" stroke-width="3.2" stroke-linecap="round"/>`,
  ),
  pixel: tile(
    diag("#F8FAFC", "#CBD5E1"),
    `<rect x="14" y="14" width="11" height="11" rx="2.5" fill="#F43F5E"/><rect x="27" y="14" width="11" height="11" rx="2.5" fill="#F59E0B"/>` +
      `<rect x="40" y="14" width="11" height="11" rx="2.5" fill="#EAB308"/><rect x="14" y="27" width="11" height="11" rx="2.5" fill="#10B981"/>` +
      `<rect x="27" y="27" width="11" height="11" rx="2.5" fill="#06B6D4"/><rect x="40" y="27" width="11" height="11" rx="2.5" fill="#3B82F6"/>` +
      `<rect x="14" y="40" width="11" height="11" rx="2.5" fill="#8B5CF6"/><rect x="27" y="40" width="11" height="11" rx="2.5" fill="#EC4899"/>` +
      `<rect x="40" y="40" width="11" height="11" rx="2.5" fill="#64748B"/>`,
  ),
  trash: tile(
    diag("#475569", "#1E293B"),
    `<path d="M20 24h24l-2.4 24a3 3 0 0 1-3 2.7H25.4a3 3 0 0 1-3-2.7z" fill="#E2E8F0" fill-opacity=".88"/>` +
      `<path d="M17 21h30M27 21v-3h10v3" stroke="#F8FAFC" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<path d="M28 29v15M36 29v15" stroke="#475569" stroke-width="2.4" stroke-linecap="round"/>`,
  ),
};

/** An item's icon: its own, or its label's initial on a neutral tile. */
export function appIcon(name: string, label: string): string {
  return (
    APP_ICONS[name] ??
    tile(
      diag("#6366F1", "#312E81"),
      `<text x="32" y="42" font-family="sans-serif" font-size="28" font-weight="700" fill="#ffffff" text-anchor="middle">${
        label.slice(0, 1).toUpperCase() || "?"
      }</text>`,
    )
  );
}

export const GLYPHS = {
  // Original EwokOS Orbital Prism system emblem (hexagonal shield + geometric E core)
  ewok: glyph(
    `<polygon points="12,2.2 20.5,7.1 20.5,16.9 12,21.8 3.5,16.9 3.5,7.1" stroke="#ffffff" stroke-width="1.9" stroke-linejoin="round" fill="#ffffff" fill-opacity=".12"/>` +
      `<path d="M8.4 8.3h7.4M8.4 12h5.2M8.4 15.7h7.4M8.4 8.3v7.4" stroke="#ffffff" stroke-width="2.1" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<circle cx="16.2" cy="12" r="1.4" fill="#38BDF8"/>`,
  ),
  wifi: glyph(
    `<path d="M2.5 9a14 14 0 0 1 19 0M5.8 12.4a9.3 9.3 0 0 1 12.4 0M9 15.7a4.6 4.6 0 0 1 6 0" stroke="#ffffff" stroke-width="2" stroke-linecap="round"/><circle cx="12" cy="19" r="1.6" fill="#ffffff"/>`,
  ),
  battery: glyph(
    `<rect x="2" y="7" width="18" height="10" rx="2.6" stroke="#ffffff" stroke-opacity=".6" stroke-width="1.4"/><rect x="4" y="9" width="12" height="6" rx="1.2" fill="#ffffff"/><path d="M21.6 10.5v3" stroke="#ffffff" stroke-opacity=".6" stroke-width="1.6" stroke-linecap="round"/>`,
  ),
  search: glyph(
    `<circle cx="10.5" cy="10.5" r="6" stroke="#ffffff" stroke-width="2"/><path d="M15 15l5 5" stroke="#ffffff" stroke-width="2.2" stroke-linecap="round"/>`,
  ),
  controls: glyph(
    `<rect x="3" y="5" width="18" height="6" rx="3" stroke="#ffffff" stroke-width="1.8"/><circle cx="17.5" cy="8" r="1.6" fill="#ffffff"/>` +
      `<rect x="3" y="13" width="18" height="6" rx="3" stroke="#ffffff" stroke-width="1.8"/><circle cx="6.5" cy="16" r="1.6" fill="#ffffff"/>`,
  ),
  check: glyph(`<path d="M5 12.5l4.5 4.5L19 7.5" stroke="#ffffff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>`),
} as const;

export const GLYPHS_DARK = {
  ewok: glyph(
    `<polygon points="12,2.2 20.5,7.1 20.5,16.9 12,21.8 3.5,16.9 3.5,7.1" stroke="#1D1D1F" stroke-width="1.9" stroke-linejoin="round" fill="#1D1D1F" fill-opacity=".08"/>` +
      `<path d="M8.4 8.3h7.4M8.4 12h5.2M8.4 15.7h7.4M8.4 8.3v7.4" stroke="#1D1D1F" stroke-width="2.1" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<circle cx="16.2" cy="12" r="1.4" fill="#007AFF"/>`,
  ),
  wifi: glyph(
    `<path d="M2.5 9a14 14 0 0 1 19 0M5.8 12.4a9.3 9.3 0 0 1 12.4 0M9 15.7a4.6 4.6 0 0 1 6 0" stroke="#1D1D1F" stroke-width="2" stroke-linecap="round"/><circle cx="12" cy="19" r="1.6" fill="#1D1D1F"/>`,
  ),
  battery: glyph(
    `<rect x="2" y="7" width="18" height="10" rx="2.6" stroke="#1D1D1F" stroke-opacity=".55" stroke-width="1.4"/><rect x="4" y="9" width="12" height="6" rx="1.2" fill="#1D1D1F"/><path d="M21.6 10.5v3" stroke="#1D1D1F" stroke-opacity=".55" stroke-width="1.6" stroke-linecap="round"/>`,
  ),
  search: glyph(
    `<circle cx="10.5" cy="10.5" r="6" stroke="#1D1D1F" stroke-width="2"/><path d="M15 15l5 5" stroke="#1D1D1F" stroke-width="2.2" stroke-linecap="round"/>`,
  ),
  controls: glyph(
    `<rect x="3" y="5" width="18" height="6" rx="3" stroke="#1D1D1F" stroke-width="1.8"/><circle cx="17.5" cy="8" r="1.6" fill="#1D1D1F"/>` +
      `<rect x="3" y="13" width="18" height="6" rx="3" stroke="#1D1D1F" stroke-width="1.8"/><circle cx="6.5" cy="16" r="1.6" fill="#1D1D1F"/>`,
  ),
} as const;
