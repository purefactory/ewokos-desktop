// EwokOS Apple macOS Big Sur / Sequoia-inspired vector icon system.
//
// Unified 128x128 G2-continuous squircle geometry, consistent overhead studio
// lighting, subtle contact drop shadows, glass-bevel inner rims, and sculpted
// multi-layered 3D materials — rasterized at 4x supersampling for zero jaggies.

const uri = (svg: string) => `data:image/svg+xml,${encodeURIComponent(svg)}`;

// Official Apple macOS continuous-curvature squircle (112x112 centered at 8,8
// inside a 128x128 canvas so ambient drop shadows never clip).
const SQ =
  "M8 36C8 15.2 15.2 8 36 8H92C112.8 8 120 15.2 120 36V92C120 112.8 112.8 120 92 120H36C15.2 120 8 112.8 8 92Z";

// Inset 0.75px path for the crisp inner glass specular rim.
const SQ_IN =
  "M8.75 36.2C8.75 15.9 15.9 8.75 36.2 8.75H91.8C112.1 8.75 119.25 15.9 119.25 36.2V91.8C119.25 112.1 112.1 119.25 91.8 119.25H36.2C15.9 119.25 8.75 112.1 8.75 91.8Z";

interface TileOpts {
  defs: string;
  body: string;
  bgFill?: string;
  glossTop?: number;
  rimTop?: number;
  darkTile?: boolean;
}

function tile(opts: TileOpts): string {
  const fill = opts.bgFill ?? "url(#bg)";
  const glossTop = opts.glossTop ?? 0.22;
  const rimTop = opts.rimTop ?? (opts.darkTile ? 0.34 : 0.52);
  const rimBot = opts.darkTile ? 0.1 : 0.16;
  const outerStroke = opts.darkTile ? 0.32 : 0.18;

  return uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128">` +
      `<defs>` +
      `<clipPath id="sq"><path d="${SQ}"/></clipPath>` +
      `<filter id="ts" x="-12%" y="-10%" width="124%" height="128%">` +
      `<feDropShadow dx="0" dy="3.2" stdDeviation="3.2" flood-color="#000000" flood-opacity="0.34"/>` +
      `</filter>` +
      `<filter id="fg" x="-22%" y="-20%" width="144%" height="152%">` +
      `<feDropShadow dx="0" dy="3.4" stdDeviation="3.0" flood-color="#000000" flood-opacity="0.28"/>` +
      `</filter>` +
      `<filter id="fgSoft" x="-22%" y="-20%" width="144%" height="152%">` +
      `<feDropShadow dx="0" dy="2.2" stdDeviation="2.2" flood-color="#000000" flood-opacity="0.20"/>` +
      `</filter>` +
      `<linearGradient id="gloss" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0" stop-color="#ffffff" stop-opacity="${glossTop}"/>` +
      `<stop offset="0.38" stop-color="#ffffff" stop-opacity="0.03"/>` +
      `<stop offset="0.72" stop-color="#000000" stop-opacity="0"/>` +
      `<stop offset="1" stop-color="#000000" stop-opacity="0.16"/>` +
      `</linearGradient>` +
      `<linearGradient id="rim" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0" stop-color="#ffffff" stop-opacity="${rimTop}"/>` +
      `<stop offset="0.32" stop-color="#ffffff" stop-opacity="0.08"/>` +
      `<stop offset="0.78" stop-color="#ffffff" stop-opacity="0.04"/>` +
      `<stop offset="1" stop-color="#ffffff" stop-opacity="${rimBot}"/>` +
      `</linearGradient>` +
      `${opts.defs}` +
      `</defs>` +
      // Grounded squircle base with realistic contact shadow
      `<path d="${SQ}" fill="${fill}" filter="url(#ts)"/>` +
      // Clipped interior: studio lighting + subject artwork
      `<g clip-path="url(#sq)">` +
      `<path d="${SQ}" fill="url(#gloss)"/>` +
      `${opts.body}` +
      `</g>` +
      // Precision inner glass specular rim + subtle dark outer edge
      `<path d="${SQ_IN}" fill="none" stroke="url(#rim)" stroke-width="1.35"/>` +
      `<path d="${SQ}" fill="none" stroke="#000000" stroke-opacity="${outerStroke}" stroke-width="0.9"/>` +
      `</svg>`,
  );
}

const vgrad = (id: string, top: string, mid: string, bot: string) =>
  `<linearGradient id="${id}" x1="0" y1="0" x2="0" y2="1">` +
  `<stop offset="0" stop-color="${top}"/>` +
  `<stop offset="0.52" stop-color="${mid}"/>` +
  `<stop offset="1" stop-color="${bot}"/>` +
  `</linearGradient>`;

function glyph(body: string, viewBox = "0 0 24 24"): string {
  return uri(`<svg xmlns="http://www.w3.org/2000/svg" viewBox="${viewBox}" fill="none">${body}</svg>`);
}

export const APP_ICONS: Record<string, string> = {
  // 1. Finder — Flagship pearlescent white studio tile + sculpted 3D sapphire-azure glass folder
  finder: tile({
    glossTop: 0.36,
    rimTop: 0.85,
    defs:
      vgrad("bg", "#FFFFFF", "#F1F5FB", "#DAE3F0") +
      `<radialGradient id="fAmb" cx="0.5" cy="0.62" r="0.48">` +
      `<stop offset="0" stop-color="#0A66E8" stop-opacity="0.18"/>` +
      `<stop offset="1" stop-color="#0A66E8" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<filter id="fDrop" x="-22%" y="-20%" width="144%" height="156%">` +
      `<feDropShadow dx="0" dy="4.2" stdDeviation="3.6" flood-color="#083B99" flood-opacity="0.30"/>` +
      `</filter>` +
      vgrad("fTab", "#38BDF8", "#0E8CE8", "#075BB8") +
      vgrad("fSheet", "#FFFFFF", "#F4F9FF", "#DCEBFF") +
      `<linearGradient id="fFace" x1="0.15" y1="0" x2="0.85" y2="1">` +
      `<stop offset="0" stop-color="#60D2FF"/>` +
      `<stop offset="0.46" stop-color="#1E88FF"/>` +
      `<stop offset="1" stop-color="#0952CC"/>` +
      `</linearGradient>` +
      `<linearGradient id="fSheen" x1="0" y1="0" x2="0.7" y2="1">` +
      `<stop offset="0" stop-color="#FFFFFF" stop-opacity="0.36"/>` +
      `<stop offset="0.55" stop-color="#FFFFFF" stop-opacity="0.06"/>` +
      `<stop offset="1" stop-color="#FFFFFF" stop-opacity="0"/>` +
      `</linearGradient>`,
    body:
      // Soft sapphire ambient bounce on the pearlescent studio tile
      `<rect x="8" y="8" width="112" height="112" fill="url(#fAmb)"/>` +
      `<g filter="url(#fDrop)">` +
      // Sculpted back folder tab shell
      `<path d="M23 41.5C23 35.7 27.7 31 33.5 31H51.2C54.6 31 57.4 32.5 59.6 35.1L63.3 39.5C64.7 41.1 66.5 41.8 68.8 41.8H94.5C100.3 41.8 105 46.5 105 52.3V85.5C105 92.4 99.4 98 92.5 98H35.5C28.6 98 23 92.4 23 85.5Z" fill="url(#fTab)"/>` +
      // Subtle crisp frosted paper sheet peeking just above the front pocket
      `<rect x="30" y="45" width="68" height="18" rx="5.5" fill="url(#fSheet)"/>` +
      // Main 3D sculpted sapphire-glass front folder plate
      `<path d="M23 58C23 52.5 27.5 48 33 48H95C100.5 48 105 52.5 105 58V85.5C105 92.4 99.4 98 92.5 98H35.5C28.6 98 23 92.4 23 85.5Z" fill="url(#fFace)"/>` +
      // Silky diagonal glass reflection across the upper front leaf
      `<path d="M33 48H95C100.5 48 105 52.5 105 58V63C82 59 53 66 23 76V58C23 52.5 27.5 48 33 48Z" fill="url(#fSheen)"/>` +
      // Precision bright ice-white top specular lip on the front flap
      `<path d="M33 48.9H95C99.8 48.9 103.8 52.4 104.2 57" fill="none" stroke="#FFFFFF" stroke-opacity="0.78" stroke-width="1.5"/>` +
      // Subtle architectural double-rib crease near the bottom edge (clean luxury detail)
      `<path d="M32 86.5H96" stroke="#063996" stroke-opacity="0.22" stroke-width="1.5" stroke-linecap="round"/>` +
      `<path d="M32 88H96" stroke="#BAE6FD" stroke-opacity="0.34" stroke-width="1.1" stroke-linecap="round"/>` +
      `</g>`,
  }),

  // 2. Music — Original EwokOS sculpted 3D ceramic harmonic soundwave + acoustic ripple arcs
  music: tile({
    defs:
      vgrad("bg", "#FF6882", "#EC2356", "#B80D44") +
      `<radialGradient id="mGlow" cx="0.28" cy="0.18" r="0.78">` +
      `<stop offset="0" stop-color="#FFA6B8" stop-opacity="0.54"/>` +
      `<stop offset="1" stop-color="#B80D44" stop-opacity="0"/>` +
      `</radialGradient>` +
      vgrad("bar", "#FFFFFF", "#FFF4F7", "#FFD4E0") +
      vgrad("barCenter", "#FFFFFF", "#FFFFFF", "#FFE0EA"),
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#mGlow)"/>` +
      // Subtle translucent concentric acoustic soundstage rings
      `<circle cx="64" cy="64" r="41" fill="#FFFFFF" fill-opacity="0.06" stroke="#FFFFFF" stroke-opacity="0.20" stroke-width="1.4"/>` +
      `<circle cx="64" cy="64" r="31" fill="none" stroke="#FFFFFF" stroke-opacity="0.14" stroke-width="1.1"/>` +
      // Sculpted 3D pearlescent ceramic 5-bar harmonic equalizer waveform
      `<g filter="url(#fg)">` +
      `<rect x="30" y="53" width="9.5" height="22" rx="4.75" fill="url(#bar)"/>` +
      `<rect x="44.6" y="39" width="9.5" height="50" rx="4.75" fill="url(#bar)"/>` +
      `<rect x="59.25" y="29" width="9.5" height="70" rx="4.75" fill="url(#barCenter)"/>` +
      `<rect x="73.9" y="43" width="9.5" height="42" rx="4.75" fill="url(#bar)"/>` +
      `<rect x="88.5" y="51" width="9.5" height="26" rx="4.75" fill="url(#bar)"/>` +
      // Delicate specular top-cap highlights for tactile glossy ceramic finish
      `<g fill="#FFFFFF" fill-opacity="0.78">` +
      `<circle cx="34.75" cy="57.4" r="1.7"/>` +
      `<circle cx="49.35" cy="43.4" r="1.7"/>` +
      `<circle cx="64" cy="33.4" r="1.8"/>` +
      `<circle cx="78.65" cy="47.4" r="1.7"/>` +
      `<circle cx="93.25" cy="55.4" r="1.7"/>` +
      `</g>` +
      `</g>`,
  }),

  // 3. Video — Deep Apple TV / Cinema midnight obsidian + luminous sapphire glass play lens
  video: tile({
    darkTile: true,
    glossTop: 0.18,
    defs:
      vgrad("bg", "#2D364A", "#181E2E", "#0B0F1A") +
      `<radialGradient id="vGlow" cx="0.5" cy="0.48" r="0.58">` +
      `<stop offset="0" stop-color="#38BDF8" stop-opacity="0.34"/>` +
      `<stop offset="0.55" stop-color="#2563EB" stop-opacity="0.16"/>` +
      `<stop offset="1" stop-color="#0B0F1A" stop-opacity="0"/>` +
      `</radialGradient>` +
      vgrad("ringOut", "#E2E8F0", "#94A3B8", "#475569") +
      vgrad("disc", "#38BDF8", "#1D6FF2", "#1039A8") +
      vgrad("play", "#FFFFFF", "#F0F9FF", "#D6E8FF"),
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#vGlow)"/>` +
      `<g filter="url(#fg)">` +
      // Brushed anodized metallic cinema lens ring
      `<circle cx="64" cy="64" r="39.5" fill="url(#ringOut)"/>` +
      `<circle cx="64" cy="64" r="34.5" fill="url(#disc)"/>` +
      // Soft top glass dome reflection inside the sapphire lens
      `<path d="M35.5 53C41.5 38.5 57.5 31 73 34.5C82.5 36.7 89.8 43 93.2 51.5C78 46.5 53 47.5 35.5 53Z" fill="#FFFFFF" fill-opacity="0.22"/>` +
      `<circle cx="64" cy="64" r="34.5" fill="none" stroke="#FFFFFF" stroke-opacity="0.48" stroke-width="1.3"/>` +
      `</g>` +
      // Plump, organically rounded 3D play prism centered optically
      `<g filter="url(#fgSoft)">` +
      `<path d="M55.5 50.8C55.5 47.5 59.1 45.5 61.9 47.2L81.4 59.2C84.1 60.9 84.1 64.9 81.4 66.6L61.9 78.6C59.1 80.3 55.5 78.3 55.5 75Z" fill="url(#play)"/>` +
      `</g>`,
  }),

  // 4. Studio 3D — Seamlessly joined Cinema 4D beveled isometric ceramic-glass cube
  studio3d: tile({
    defs:
      vgrad("bg", "#7C6DF8", "#4F46E5", "#2B2288") +
      `<radialGradient id="glow" cx="0.35" cy="0.2" r="0.78">` +
      `<stop offset="0" stop-color="#C4B5FD" stop-opacity="0.52"/>` +
      `<stop offset="1" stop-color="#2B2288" stop-opacity="0"/>` +
      `</radialGradient>` +
      // Unified smooth rounded hexagonal silhouette so all 3 faces join with zero corner notches
      `<clipPath id="cubeClip">` +
      `<path d="M60.4 25.3C62.6 24 65.4 24 67.6 25.3L94.6 40.9C96.8 42.2 98.2 44.5 98.2 47.1V78.3C98.2 80.9 96.8 83.2 94.6 84.5L67.6 100.1C65.4 101.4 62.6 101.4 60.4 100.1L33.4 84.5C31.2 83.2 29.8 80.9 29.8 78.3V47.1C29.8 44.5 31.2 42.2 33.4 40.9Z"/>` +
      `</clipPath>` +
      `<linearGradient id="topF" x1="0" y1="0" x2="1" y2="1">` +
      `<stop offset="0" stop-color="#FFFFFF"/>` +
      `<stop offset="1" stop-color="#DBEAFE"/>` +
      `</linearGradient>` +
      `<linearGradient id="leftF" x1="0" y1="0" x2="0.8" y2="1">` +
      `<stop offset="0" stop-color="#C7D2FE"/>` +
      `<stop offset="1" stop-color="#818CF8"/>` +
      `</linearGradient>` +
      `<linearGradient id="rightF" x1="0" y1="0" x2="1" y2="1">` +
      `<stop offset="0" stop-color="#67E8F9"/>` +
      `<stop offset="1" stop-color="#0284C7"/>` +
      `</linearGradient>`,
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#glow)"/>` +
      // Soft floor ambient occlusion beneath the levitating 3D cube
      `<ellipse cx="64" cy="105" rx="27" ry="6" fill="#130D4A" fill-opacity="0.38"/>` +
      `<g filter="url(#fg)">` +
      `<g clip-path="url(#cubeClip)">` +
      `<polygon points="64,22 100,43.5 64,64 28,43.5" fill="url(#topF)"/>` +
      `<polygon points="28,43.5 64,64 64,104 28,83" fill="url(#leftF)"/>` +
      `<polygon points="100,43.5 64,64 64,104 100,83" fill="url(#rightF)"/>` +
      `<path d="M64 64V103" stroke="#FFFFFF" stroke-opacity="0.58" stroke-width="1.5"/>` +
      `<path d="M29 44L64 64L99 44" fill="none" stroke="#FFFFFF" stroke-opacity="0.88" stroke-width="1.6" stroke-linejoin="round"/>` +
      `</g>` +
      `</g>`,
  }),

  // 5. Prism — Luxury obsidian optical chamber + refractive crystal glass pyramid & rainbow dispersion
  prism: tile({
    darkTile: true,
    glossTop: 0.17,
    defs:
      vgrad("bg", "#253047", "#121A2C", "#080D18") +
      `<radialGradient id="neb" cx="0.52" cy="0.56" r="0.62">` +
      `<stop offset="0" stop-color="#38BDF8" stop-opacity="0.34"/>` +
      `<stop offset="0.55" stop-color="#7C3AED" stop-opacity="0.18"/>` +
      `<stop offset="1" stop-color="#080D18" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<radialGradient id="caustic" cx="0.52" cy="0.60" r="0.28">` +
      `<stop offset="0" stop-color="#FFFFFF" stop-opacity="0.45"/>` +
      `<stop offset="1" stop-color="#FFFFFF" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<linearGradient id="beamIn" x1="0" y1="0" x2="1" y2="0">` +
      `<stop offset="0" stop-color="#FFFBEB" stop-opacity="0.12"/>` +
      `<stop offset="1" stop-color="#FFFFFF" stop-opacity="0.98"/>` +
      `</linearGradient>` +
      `<linearGradient id="spec1" x1="0" y1="0" x2="1" y2="0">` +
      `<stop offset="0" stop-color="#FDE047" stop-opacity="0.98"/>` +
      `<stop offset="1" stop-color="#F97316" stop-opacity="0.18"/>` +
      `</linearGradient>` +
      `<linearGradient id="spec2" x1="0" y1="0" x2="1" y2="0">` +
      `<stop offset="0" stop-color="#34D399" stop-opacity="0.95"/>` +
      `<stop offset="1" stop-color="#06B6D4" stop-opacity="0.18"/>` +
      `</linearGradient>` +
      `<linearGradient id="spec3" x1="0" y1="0" x2="1" y2="0">` +
      `<stop offset="0" stop-color="#38BDF8" stop-opacity="0.98"/>` +
      `<stop offset="1" stop-color="#6366F1" stop-opacity="0.18"/>` +
      `</linearGradient>` +
      `<linearGradient id="spec4" x1="0" y1="0" x2="1" y2="0">` +
      `<stop offset="0" stop-color="#C084FC" stop-opacity="0.98"/>` +
      `<stop offset="1" stop-color="#EC4899" stop-opacity="0.18"/>` +
      `</linearGradient>` +
      `<linearGradient id="glL" x1="0" y1="0" x2="1" y2="1">` +
      `<stop offset="0" stop-color="#FFFFFF" stop-opacity="0.94"/>` +
      `<stop offset="0.55" stop-color="#E0F2FE" stop-opacity="0.48"/>` +
      `<stop offset="1" stop-color="#93C5FD" stop-opacity="0.24"/>` +
      `</linearGradient>` +
      `<linearGradient id="glR" x1="0" y1="0" x2="1" y2="1">` +
      `<stop offset="0" stop-color="#7DD3FC" stop-opacity="0.68"/>` +
      `<stop offset="1" stop-color="#6366F1" stop-opacity="0.28"/>` +
      `</linearGradient>`,
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#neb)"/>` +
      `<polygon points="10,74 47,60 49,64.5 10,81" fill="url(#beamIn)"/>` +
      `<polygon points="75,58 118,45 118,52 77,62.5" fill="url(#spec1)"/>` +
      `<polygon points="77,62.5 118,54 118,61 79,67" fill="url(#spec2)"/>` +
      `<polygon points="79,67 118,64 118,71 81,71.5" fill="url(#spec3)"/>` +
      `<polygon points="81,71.5 118,74 118,82 83,76" fill="url(#spec4)"/>` +
      `<g filter="url(#fg)">` +
      `<path d="M60.8 27.6C62.2 25.1 65.8 25.1 67.2 27.6L99.5 87.2C100.9 89.7 99.1 92.8 96.2 92.8H31.8C28.9 92.8 27.1 89.7 28.5 87.2Z" fill="url(#glL)"/>` +
      `<path d="M64 25.8C65.4 25.8 66.5 26.5 67.2 27.6L99.5 87.2C100.9 89.7 99.1 92.8 96.2 92.8H64Z" fill="url(#glR)"/>` +
      `<circle cx="63" cy="64" r="18" fill="url(#caustic)"/>` +
      `<path d="M60.8 27.6C62.2 25.1 65.8 25.1 67.2 27.6L99.5 87.2C100.9 89.7 99.1 92.8 96.2 92.8H31.8C28.9 92.8 27.1 89.7 28.5 87.2Z" fill="none" stroke="#FFFFFF" stroke-opacity="0.62" stroke-width="1.5" stroke-linejoin="round"/>` +
      `<path d="M64 27.5V91.8" stroke="#FFFFFF" stroke-opacity="0.52" stroke-width="1.2"/>` +
      `</g>`,
  }),

  // 6. Weather — Authentic Apple macOS Sequoia Weather icon (radiant sky + 3D sun + volumetric cloud)
  weather: tile({
    defs:
      vgrad("bg", "#5AC8FA", "#2484F5", "#1252CC") +
      `<radialGradient id="sunHalo" cx="0.64" cy="0.34" r="0.42">` +
      `<stop offset="0" stop-color="#FFF282" stop-opacity="0.58"/>` +
      `<stop offset="0.55" stop-color="#FFCC33" stop-opacity="0.16"/>` +
      `<stop offset="1" stop-color="#2484F5" stop-opacity="0"/>` +
      `</radialGradient>` +
      `<radialGradient id="sun" cx="0.38" cy="0.32" r="0.68">` +
      `<stop offset="0" stop-color="#FFF59D"/>` +
      `<stop offset="0.55" stop-color="#FFD426"/>` +
      `<stop offset="1" stop-color="#FF9500"/>` +
      `</radialGradient>` +
      vgrad("cloud", "#FFFFFF", "#F2F7FE", "#D4E4F7"),
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#sunHalo)"/>` +
      `<g filter="url(#fgSoft)">` +
      `<circle cx="77" cy="46" r="21.5" fill="url(#sun)"/>` +
      `</g>` +
      `<g filter="url(#fg)">` +
      `<path d="M38.5 91H84.5C94.7 91 103 82.9 103 72.8C103 63.3 95.7 55.6 86.4 54.7C83.1 43.3 72.6 35 60.2 35C45.3 35 33.2 47 33.2 61.9C33.2 62.3 33.2 62.8 33.3 63.2C26.7 65.3 22 71.4 22 78.7C22 85.5 29.3 91 38.5 91Z" fill="url(#cloud)"/>` +
      `<path d="M38.5 90.2H84.5C94.1 90.2 101.9 82.8 102.2 73.4" fill="none" stroke="#93C5FD" stroke-opacity="0.38" stroke-width="1.6"/>` +
      `</g>`,
  }),

  // 7. Settings — Authentic Apple macOS brushed-titanium plate + unified userSpace CNC aluminum gear
  settings: tile({
    glossTop: 0.34,
    rimTop: 0.78,
    defs:
      vgrad("bg", "#EEF1F5", "#CFD6E0", "#A6B0BE") +
      `<radialGradient id="well" cx="0.5" cy="0.46" r="0.52">` +
      `<stop offset="0" stop-color="#273244"/>` +
      `<stop offset="0.72" stop-color="#3E4C61"/>` +
      `<stop offset="1" stop-color="#5B697D"/>` +
      `</radialGradient>` +
      // userSpaceOnUse ensures overhead brushed-aluminum lighting sweeps uniformly across ALL 8 teeth!
      `<linearGradient id="metal" gradientUnits="userSpaceOnUse" x1="64" y1="22" x2="64" y2="106">` +
      `<stop offset="0" stop-color="#FFFFFF"/>` +
      `<stop offset="0.45" stop-color="#D8E0EA"/>` +
      `<stop offset="1" stop-color="#7B8799"/>` +
      `</linearGradient>` +
      vgrad("hub", "#5B697D", "#2E3A4E", "#1A2332") +
      vgrad("ring", "#FFFFFF", "#E2E8F0", "#94A3B8"),
    body:
      `<circle cx="64" cy="64" r="44" fill="url(#well)"/>` +
      `<circle cx="64" cy="64" r="44" fill="none" stroke="#0F172A" stroke-opacity="0.30" stroke-width="1.6"/>` +
      `<circle cx="64" cy="65.2" r="43.5" fill="none" stroke="#FFFFFF" stroke-opacity="0.48" stroke-width="1.1"/>` +
      `<g filter="url(#fg)">` +
      `<g fill="url(#metal)">` +
      `<rect x="58" y="23" width="12" height="82" rx="5.2"/>` +
      `<rect x="58" y="23" width="12" height="82" rx="5.2" transform="rotate(45 64 64)"/>` +
      `<rect x="58" y="23" width="12" height="82" rx="5.2" transform="rotate(90 64 64)"/>` +
      `<rect x="58" y="23" width="12" height="82" rx="5.2" transform="rotate(135 64 64)"/>` +
      `<circle cx="64" cy="64" r="30.5"/>` +
      `</g>` +
      // Machined chamfer ring + deep anodized recessed hub + precision center collar
      `<circle cx="64" cy="64" r="22.8" fill="url(#hub)"/>` +
      `<circle cx="64" cy="64" r="22.8" fill="none" stroke="#FFFFFF" stroke-opacity="0.58" stroke-width="1.2"/>` +
      `<circle cx="64" cy="64" r="14.5" fill="url(#ring)"/>` +
      `<circle cx="64" cy="64" r="7.2" fill="#334155"/>` +
      `<circle cx="64" cy="64" r="7.2" fill="none" stroke="#0F172A" stroke-opacity="0.35" stroke-width="1"/>` +
      `</g>`,
  }),

  // 8b. Agent — Deep Indigo-Violet studio tile + crisp luminous AI spark emblem
  agent: tile({
    darkTile: true,
    defs:
      vgrad("bg", "#818CF8", "#4F46E5", "#312E81") +
      `<radialGradient id="agGlow" cx="0.32" cy="0.22" r="0.76">` +
      `<stop offset="0" stop-color="#E0E7FF" stop-opacity="0.52"/>` +
      `<stop offset="1" stop-color="#312E81" stop-opacity="0"/>` +
      `</radialGradient>` +
      vgrad("agCore", "#FFFFFF", "#EEF2FF", "#C7D2FE"),
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#agGlow)"/>` +
      `<g filter="url(#fg)">` +
      `<rect x="24" y="28" width="80" height="62" rx="20" fill="#FFFFFF" fill-opacity="0.16" stroke="#FFFFFF" stroke-opacity="0.45" stroke-width="1.6"/>` +
      `<path d="M44 90L38 104L58 90Z" fill="#FFFFFF" fill-opacity="0.22"/>` +
      `<path d="M64 38L70.2 53.8L86 60L70.2 66.2L64 82L57.8 66.2L42 60L57.8 53.8Z" fill="url(#agCore)"/>` +
      `<circle cx="88" cy="42" r="4" fill="#A5B4FC"/>` +
      `</g>`,
  }),

  // 8. Hello — Warm Apple Amber-Tangerine studio tile + sculpted 3D faceted 4-point compass star
  hello: tile({
    defs:
      vgrad("bg", "#FFC444", "#FF8B1F", "#E6520B") +
      `<radialGradient id="glow" cx="0.30" cy="0.18" r="0.78">` +
      `<stop offset="0" stop-color="#FFF0A8" stop-opacity="0.58"/>` +
      `<stop offset="1" stop-color="#E6520B" stop-opacity="0"/>` +
      `</radialGradient>` +
      vgrad("lit", "#FFFFFF", "#FFF7ED", "#FFEDD5") +
      vgrad("shade", "#FDE68A", "#FDBA74", "#FB923C") +
      vgrad("jewel", "#FB923C", "#EA580C", "#C2410C"),
    body:
      `<rect x="8" y="8" width="112" height="112" fill="url(#glow)"/>` +
      `<circle cx="64" cy="64" r="37" fill="#FFFFFF" fill-opacity="0.10" stroke="#FFFFFF" stroke-opacity="0.34" stroke-width="1.8"/>` +
      `<circle cx="64" cy="64" r="31.5" fill="none" stroke="#FFFFFF" stroke-opacity="0.18" stroke-width="1"/>` +
      `<g filter="url(#fg)">` +
      `<path d="M64 24L72.8 55.2L104 64L72.8 72.8L64 104L55.2 72.8L24 64L55.2 55.2Z" fill="url(#lit)"/>` +
      `<path d="M64 24L72.8 55.2L64 64Z" fill="url(#shade)" fill-opacity="0.62"/>` +
      `<path d="M104 64L72.8 72.8L64 64Z" fill="url(#shade)" fill-opacity="0.72"/>` +
      `<path d="M64 104L55.2 72.8L64 64Z" fill="url(#shade)" fill-opacity="0.62"/>` +
      `<path d="M24 64L55.2 55.2L64 64Z" fill="url(#shade)" fill-opacity="0.48"/>` +
      `<circle cx="64" cy="64" r="7.5" fill="url(#jewel)"/>` +
      `<circle cx="64" cy="64" r="7.5" fill="none" stroke="#FFFFFF" stroke-opacity="0.85" stroke-width="1.4"/>` +
      `<circle cx="61.8" cy="61.8" r="2.1" fill="#FFFFFF" fill-opacity="0.65"/>` +
      `</g>`,
  }),

  // 9. Task Manager — Authentic macOS Activity Monitor emerald-glass bezel + glowing OLED ECG scope
  taskmgr: tile({
    darkTile: true,
    defs:
      vgrad("bg", "#1EC786", "#0D8A62", "#064E3B") +
      vgrad("screen", "#0B1F1D", "#09181A", "#050F12") +
      `<linearGradient id="waveFill" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0" stop-color="#34D399" stop-opacity="0.48"/>` +
      `<stop offset="1" stop-color="#10B981" stop-opacity="0.02"/>` +
      `</linearGradient>` +
      `<linearGradient id="waveLine" x1="0" y1="0" x2="1" y2="0">` +
      `<stop offset="0" stop-color="#6EE7B7"/>` +
      `<stop offset="0.55" stop-color="#34D399"/>` +
      `<stop offset="1" stop-color="#ECFDF5"/>` +
      `</linearGradient>`,
    body:
      `<g filter="url(#fg)">` +
      `<rect x="18" y="22" width="92" height="84" rx="19" fill="url(#screen)"/>` +
      `<rect x="18.75" y="22.75" width="90.5" height="82.5" rx="18.25" fill="none" stroke="#A7F3D0" stroke-opacity="0.34" stroke-width="1.5"/>` +
      // Subtle curved OLED screen top glass reflection
      `<path d="M37 22.8H91C100.8 22.8 109.2 30.8 109.2 41V46C86 41 52 44 18.8 54V41C18.8 30.8 27.2 22.8 37 22.8Z" fill="#FFFFFF" fill-opacity="0.05"/>` +
      // Crisp oscilloscope calibration gridlines
      `<g stroke="#34D399" stroke-opacity="0.14" stroke-width="1">` +
      `<path d="M24 44H104M24 64H104M24 84H104"/>` +
      `<path d="M44 28V100M64 28V100M84 28V100"/>` +
      `</g>` +
      // Translucent area under live pulse curve
      `<path d="M23 69H38L45 53L54 79L64 38L74 74L82 58L89 69H103V95C103 99.8 99.2 103.5 94.5 103.5H31.5C26.8 103.5 23 99.8 23 95Z" fill="url(#waveFill)"/>` +
      // Soft phosphor halo behind ECG waveform
      `<path d="M23 69H38L45 53L54 79L64 38L74 74L82 58L89 69H102" fill="none" stroke="#34D399" stroke-opacity="0.26" stroke-width="8.0" stroke-linecap="round" stroke-linejoin="round"/>` +
      // Razor-crisp glowing macOS Activity Monitor heartbeat trace
      `<path d="M23 69H38L45 53L54 79L64 38L74 74L82 58L89 69H102" fill="none" stroke="url(#waveLine)" stroke-width="3.8" stroke-linecap="round" stroke-linejoin="round"/>` +
      // Glowing live telemetry beacon
      `<circle cx="102" cy="69" r="6.8" fill="#34D399" fill-opacity="0.34"/>` +
      `<circle cx="102" cy="69" r="3.4" fill="#FFFFFF"/>` +
      `</g>`,
  }),

  // System auxiliary icons (same Apple continuous squircle + studio lighting standard)
  terminal: tile({
    darkTile: true,
    glossTop: 0.16,
    defs:
      vgrad("bg", "#3A4252", "#1E2430", "#11151D") +
      vgrad("screen", "#181C24", "#0E1117", "#090B0F"),
    body:
      `<rect x="18" y="20" width="92" height="88" rx="18" fill="url(#screen)" stroke="#FFFFFF" stroke-opacity="0.16" stroke-width="1.4"/>` +
      `<g filter="url(#fgSoft)">` +
      `<path d="M35 47L53 62L35 77" fill="none" stroke="#38BDF8" stroke-width="6.5" stroke-linecap="round" stroke-linejoin="round"/>` +
      `<path d="M62 77H91" stroke="#F8FAFC" stroke-width="6.5" stroke-linecap="round"/>` +
      `</g>`,
  }),

  demo: tile({
    defs:
      vgrad("bg", "#818CF8", "#5B5CE6", "#3730A3") +
      vgrad("card", "#FFFFFF", "#EEF2FF", "#C7D2FE"),
    body:
      `<g filter="url(#fg)">` +
      `<rect x="24" y="31" width="80" height="54" rx="12" fill="url(#card)"/>` +
      `<rect x="24" y="31" width="80" height="16" rx="12" fill="#4338CA" fill-opacity="0.18"/>` +
      `<circle cx="35" cy="39" r="3" fill="#FB7185"/>` +
      `<circle cx="44" cy="39" r="3" fill="#FBBF24"/>` +
      `<circle cx="53" cy="39" r="3" fill="#34D399"/>` +
      `<rect x="46" y="92" width="36" height="6" rx="3" fill="#FFFFFF" fill-opacity="0.92"/>` +
      `</g>`,
  }),

  pixel: tile({
    glossTop: 0.3,
    rimTop: 0.72,
    defs: vgrad("bg", "#FFFFFF", "#E2E8F0", "#CBD5E1"),
    body:
      `<g filter="url(#fgSoft)">` +
      `<rect x="26" y="26" width="22" height="22" rx="6" fill="#F43F5E"/>` +
      `<rect x="53" y="26" width="22" height="22" rx="6" fill="#F59E0B"/>` +
      `<rect x="80" y="26" width="22" height="22" rx="6" fill="#EAB308"/>` +
      `<rect x="26" y="53" width="22" height="22" rx="6" fill="#10B981"/>` +
      `<rect x="53" y="53" width="22" height="22" rx="6" fill="#06B6D4"/>` +
      `<rect x="80" y="53" width="22" height="22" rx="6" fill="#3B82F6"/>` +
      `<rect x="26" y="80" width="22" height="22" rx="6" fill="#8B5CF6"/>` +
      `<rect x="53" y="80" width="22" height="22" rx="6" fill="#EC4899"/>` +
      `<rect x="80" y="80" width="22" height="22" rx="6" fill="#64748B"/>` +
      `</g>`,
  }),

  trash: tile({
    glossTop: 0.3,
    rimTop: 0.68,
    defs:
      vgrad("bg", "#E2E8F0", "#94A3B8", "#64748B") +
      vgrad("bin", "#F8FAFC", "#E2E8F0", "#CBD5E1"),
    body:
      `<g filter="url(#fg)">` +
      `<path d="M38 45H90L85.4 93.5C85 97.8 81.4 101 77.1 101H50.9C46.6 101 43 97.8 42.6 93.5Z" fill="url(#bin)"/>` +
      `<rect x="33" y="38" width="62" height="7" rx="3.5" fill="#FFFFFF"/>` +
      `<path d="M53 38V33.5C53 31 55 29 57.5 29H70.5C73 29 75 31 75 33.5V38" fill="none" stroke="#FFFFFF" stroke-width="4.2" stroke-linecap="round"/>` +
      `<path d="M54 56V88M64 56V88M74 56V88" stroke="#64748B" stroke-opacity="0.58" stroke-width="3.6" stroke-linecap="round"/>` +
      `</g>`,
  }),
};

/** An item's icon: its own, or its label's initial on a sculpted studio tile. */
function normalizeIconKey(raw: string): string {
  const s = (raw || "").trim().toLowerCase();
  if (!s) return "";
  if (s in APP_ICONS) return s;
  const dot = s.lastIndexOf(".");
  if (dot >= 0) {
    const tail = s.slice(dot + 1);
    if (tail in APP_ICONS) return tail;
  }
  if (s.includes("taskmgr") || s.includes("activity") || s.includes("task manager")) return "taskmgr";
  if (s.includes("studio3d") || s.includes("studio 3d")) return "studio3d";
  if (s.includes("settings")) return "settings";
  if (s.includes("terminal") || s.includes("终端") || s.includes("shell")) return "terminal";
  if (s.includes("finder")) return "finder";
  if (s.includes("music")) return "music";
  if (s.includes("video")) return "video";
  if (s.includes("prism")) return "prism";
  if (s.includes("weather") || s.includes("天气")) return "weather";
  if (s.includes("agent") || s.includes("ceo")) return "agent";
  if (s.includes("hello")) return "hello";
  return s;
}

const xBackdropCache: Record<string, string> = {};

/**
 * Standard EwokOS Apple G2-continuous squircle background tile for native X
 * applications: pearlescent studio glass base with subtle accent halo,
 * overhead gloss, grounded contact drop shadow, and crisp specular rim so
 * native X PNG icons layer cleanly on top.
 */
export function standardIconBackdrop(accent?: string): string {
  const tint = accent && /^#[0-9a-fA-F]{6}$/.test(accent) ? accent : "#3b82f6";
  const cached = xBackdropCache[tint];
  if (cached) return cached;
  const svg = tile({
    glossTop: 0.36,
    rimTop: 0.86,
    defs:
      vgrad("bg", "#FFFFFF", "#F3F6FB", "#DCE5F3") +
      `<radialGradient id="halo" cx="50%" cy="86%" r="64%">` +
      `<stop offset="0" stop-color="${tint}" stop-opacity="0.22"/>` +
      `<stop offset="0.62" stop-color="${tint}" stop-opacity="0.06"/>` +
      `<stop offset="1" stop-color="${tint}" stop-opacity="0"/>` +
      `</radialGradient>`,
    body: `<path d="${SQ}" fill="url(#halo)"/>`,
  });
  xBackdropCache[tint] = svg;
  return svg;
}

export function appIcon(name: string, label: string): string {
  const key = normalizeIconKey(name) || normalizeIconKey(label);
  return (
    APP_ICONS[key] ??
    APP_ICONS[name] ??
    tile({
      defs: vgrad("bg", "#818CF8", "#4F46E5", "#312E81"),
      body: `<text x="64" y="82" font-family="sans-serif" font-size="54" font-weight="700" fill="#ffffff" text-anchor="middle">${
        label.slice(0, 1).toUpperCase() || "?"
      }</text>`,
    })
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

export const GLYPHS_GREEN = {
  ewok: uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" shape-rendering="crispEdges">` +
      `<rect x="1" y="1" width="14" height="1" fill="#00FF41"/>` +
      `<rect x="1" y="14" width="14" height="1" fill="#00FF41"/>` +
      `<rect x="1" y="2" width="1" height="12" fill="#00FF41"/>` +
      `<rect x="14" y="2" width="1" height="12" fill="#00FF41"/>` +
      `<rect x="4" y="4" width="8" height="2" fill="#00FF41"/>` +
      `<rect x="4" y="7" width="6" height="2" fill="#00FF41"/>` +
      `<rect x="4" y="10" width="8" height="2" fill="#00FF41"/>` +
      `<rect x="4" y="4" width="2" height="8" fill="#00FF41"/>` +
      `</svg>`,
  ),
  wifi: uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" shape-rendering="crispEdges">` +
      `<rect x="2" y="4" width="12" height="2" fill="#00FF41"/>` +
      `<rect x="4" y="7" width="8" height="2" fill="#00FF41"/>` +
      `<rect x="6" y="10" width="4" height="2" fill="#00FF41"/>` +
      `<rect x="7" y="13" width="2" height="2" fill="#00FF41"/>` +
      `</svg>`,
  ),
  battery: uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 21 21" shape-rendering="crispEdges">` +
      `<rect x="1" y="5" width="17" height="2" fill="#00FF41"/>` +
      `<rect x="1" y="14" width="17" height="2" fill="#00FF41"/>` +
      `<rect x="1" y="7" width="2" height="7" fill="#00FF41"/>` +
      `<rect x="16" y="7" width="2" height="7" fill="#00FF41"/>` +
      `<rect x="4" y="8" width="9" height="5" fill="#00FF41"/>` +
      `<rect x="18" y="8" width="2" height="5" fill="#00FF41"/>` +
      `</svg>`,
  ),
  search: uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" shape-rendering="crispEdges">` +
      `<rect x="3" y="3" width="7" height="7" fill="none" stroke="#00FF41" stroke-width="2"/>` +
      `<rect x="10" y="10" width="2" height="2" fill="#00FF41"/>` +
      `<rect x="12" y="12" width="2" height="2" fill="#00FF41"/>` +
      `</svg>`,
  ),
  controls: uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" shape-rendering="crispEdges">` +
      `<rect x="2" y="3" width="12" height="4" fill="none" stroke="#00FF41" stroke-width="1.5"/>` +
      `<rect x="10" y="4" width="3" height="2" fill="#00FF41"/>` +
      `<rect x="2" y="9" width="12" height="4" fill="none" stroke="#00FF41" stroke-width="1.5"/>` +
      `<rect x="3" y="10" width="3" height="2" fill="#00FF41"/>` +
      `</svg>`,
  ),
  check: uri(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" shape-rendering="crispEdges">` +
      `<rect x="3" y="8" width="2" height="2" fill="#00FF41"/>` +
      `<rect x="5" y="10" width="2" height="2" fill="#00FF41"/>` +
      `<rect x="7" y="8" width="2" height="2" fill="#00FF41"/>` +
      `<rect x="9" y="6" width="2" height="2" fill="#00FF41"/>` +
      `<rect x="11" y="4" width="2" height="2" fill="#00FF41"/>` +
      `</svg>`,
  ),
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
  check: glyph(`<path d="M5 12.5l4.5 4.5L19 7.5" stroke="#1D1D1F" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>`),
} as const;
