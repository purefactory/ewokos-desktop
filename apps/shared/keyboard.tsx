// Apple iPadOS / iOS Adaptive Virtual Keyboard Component (`keyboard`).
//
// Shared across every EwokOS shell (`/apps/desktop`, `/apps/desktop-mobile`, …)
// via `./shared/keyboard`. Renders on the highest compositor layer
// (`kind="overlay"` -> `DESK_WIN_TYPE_NOTIFICATION`, Layer 5) with
// `pointerEvents="auto"` and `focusable={false}` so tapping keys NEVER steals
// keyboard focus from the active foreground app.
//
// Adaptive form factors:
//   - width < 640            -> "ios-compact"     (iPhone portrait iOS keyboard)
//   - 640 <= width < 900     -> "ipados-regular"  (iPad portrait 4-row + Key Flicks)
//   - width >= 900           -> "ipados-wide"     (iPadOS Pro 5-row full keyboard)
//   - floating toggle (iPad) -> "ipados-floating" (draggable compact pill keyboard)

import { cleanup, effect, host, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import {
  cycleImeSource,
  imeState,
  initImeClient,
  pageImeCandidates,
  pickImeCandidate,
  sendImeKey,
} from "./ime";
import type { ThemeTokens } from "./theme";

export type KeyboardFormFactor =
  | "ios-compact"
  | "ipados-regular"
  | "ipados-wide"
  | "ipados-floating";

export type KeyboardPage = "alpha" | "numbers" | "symbols" | "emoji";

export interface KeyboardBounds {
  x: number;
  y: number;
  width: number;
  height: number;
  cornerRadius: number;
  mode: KeyboardFormFactor;
}

export interface VirtualKeyboardProps {
  open: () => boolean;
  displayWidth: () => number;
  displayHeight: () => number;
  tokens: () => ThemeTokens;
  topInset?: () => number;
  onClose: () => void;
}

export interface VirtualKeyboardController {
  open: () => boolean;
  toggle: () => void;
  close: () => void;
  setManual: (open: boolean) => void;
}

/**
 * Computes how many logical points to smoothly push a focused window upward so
 * its focused `<Input>` sits cleanly above the docked virtual keyboard (matching
 * iOS / iPadOS keyboard avoidance), while never pushing the input above `topInset`.
 */
export function computeKeyboardPushShift(
  cursorRect: { x: number; y: number; w: number; h: number },
  kb: KeyboardBounds,
  topInset = 28,
): number {
  if (kb.mode === "ipados-floating") return 0;
  if (cursorRect.h <= 0 && cursorRect.y <= 0) return 0;
  const kbTop = kb.y;
  const inputTop = cursorRect.y;
  const inputBottom = cursorRect.y + Math.max(24, cursorRect.h);
  const margin = 10;
  const overlap = inputBottom + margin - kbTop;
  if (overlap <= 0) return 0;
  const maxSafeShift = Math.max(0, inputTop - (topInset + 12));
  return Math.max(0, Math.min(Math.round(overlap), kb.height, Math.round(maxSafeShift)));
}

/**
 * Shared reactive controller for Desktop & Mobile shells:
 * - Auto-opens the built-in soft keyboard when an `<Input>` focuses and no
 *   external hardware keyboard is actively in use (`softKeyboardMode === "auto"`).
 * - Auto-hides smoothly when the `<Input>` blurs or when physical typing starts.
 * - Supports explicit manual toggle from MenuBar / Control Center.
 */
export function createVirtualKeyboardController(): VirtualKeyboardController {
  initImeClient();
  const manualOpen = signal(false);
  const autoOpen = signal(false);
  let dismissedForFocus = false;
  let prevInputActive = false;

  effect(() => {
    const st = imeState();
    if (!st.inputActive) {
      prevInputActive = false;
      dismissedForFocus = false;
      if (autoOpen()) autoOpen.set(false);
      return;
    }

    if (!prevInputActive) {
      prevInputActive = true;
      dismissedForFocus = false;
    }

    const shouldAuto =
      st.softKeyboardMode === "always"
        ? true
        : st.softKeyboardMode === "off"
          ? false
          : !st.hwKeyboardActive;

    if (shouldAuto && !dismissedForFocus) {
      if (!autoOpen()) autoOpen.set(true);
    } else if (!shouldAuto) {
      if (autoOpen()) autoOpen.set(false);
    }
  });

  const isOpen = () => manualOpen() || autoOpen();
  const close = () => {
    dismissedForFocus = true;
    manualOpen.set(false);
    autoOpen.set(false);
  };
  const toggle = () => {
    if (isOpen()) {
      close();
    } else {
      dismissedForFocus = false;
      manualOpen.set(true);
    }
  };
  const setManual = (v: boolean) => {
    if (v) {
      dismissedForFocus = false;
      manualOpen.set(true);
    } else {
      close();
    }
  };

  return { open: isOpen, toggle, close, setManual };
}

export const VIRTUAL_KEYBOARD_WIN_ID = "virtual-keyboard";

// USB HID Usage Page 0x07 keycodes (`libs/protocol/include/desk/input.h`).
const HID = {
  NONE: 0x00,
  A: 0x04,
  B: 0x05,
  C: 0x06,
  D: 0x07,
  E: 0x08,
  F: 0x09,
  G: 0x0a,
  H: 0x0b,
  I: 0x0c,
  J: 0x0d,
  K: 0x0e,
  L: 0x0f,
  M: 0x10,
  N: 0x11,
  O: 0x12,
  P: 0x13,
  Q: 0x14,
  R: 0x15,
  S: 0x16,
  T: 0x17,
  U: 0x18,
  V: 0x19,
  W: 0x1a,
  X: 0x1b,
  Y: 0x1c,
  Z: 0x1d,
  K1: 0x1e,
  K2: 0x1f,
  K3: 0x20,
  K4: 0x21,
  K5: 0x22,
  K6: 0x23,
  K7: 0x24,
  K8: 0x25,
  K9: 0x26,
  K0: 0x27,
  ENTER: 0x28,
  ESC: 0x29,
  BACKSPACE: 0x2a,
  TAB: 0x2b,
  SPACE: 0x2c,
  MINUS: 0x2d,
  EQUAL: 0x2e,
  LEFTBRACE: 0x2f,
  RIGHTBRACE: 0x30,
  BACKSLASH: 0x31,
  SEMICOLON: 0x33,
  APOSTROPHE: 0x34,
  GRAVE: 0x35,
  COMMA: 0x36,
  DOT: 0x37,
  SLASH: 0x38,
  RIGHT: 0x4f,
  LEFT: 0x50,
  DOWN: 0x51,
  UP: 0x52,
} as const;

const MOD = {
  SHIFT: 1 << 0,
  CTRL: 1 << 1,
  ALT: 1 << 2,
  META: 1 << 3,
  CAPS: 1 << 4,
} as const;

const CHAR_TO_HID: Record<string, { code: number; shifted?: boolean }> = {
  a: { code: HID.A },
  b: { code: HID.B },
  c: { code: HID.C },
  d: { code: HID.D },
  e: { code: HID.E },
  f: { code: HID.F },
  g: { code: HID.G },
  h: { code: HID.H },
  i: { code: HID.I },
  j: { code: HID.J },
  k: { code: HID.K },
  l: { code: HID.L },
  m: { code: HID.M },
  n: { code: HID.N },
  o: { code: HID.O },
  p: { code: HID.P },
  q: { code: HID.Q },
  r: { code: HID.R },
  s: { code: HID.S },
  t: { code: HID.T },
  u: { code: HID.U },
  v: { code: HID.V },
  w: { code: HID.W },
  x: { code: HID.X },
  y: { code: HID.Y },
  z: { code: HID.Z },
  "1": { code: HID.K1 },
  "!": { code: HID.K1, shifted: true },
  "2": { code: HID.K2 },
  "@": { code: HID.K2, shifted: true },
  "3": { code: HID.K3 },
  "#": { code: HID.K3, shifted: true },
  "4": { code: HID.K4 },
  $: { code: HID.K4, shifted: true },
  "5": { code: HID.K5 },
  "%": { code: HID.K5, shifted: true },
  "6": { code: HID.K6 },
  "^": { code: HID.K6, shifted: true },
  "7": { code: HID.K7 },
  "&": { code: HID.K7, shifted: true },
  "8": { code: HID.K8 },
  "*": { code: HID.K8, shifted: true },
  "9": { code: HID.K9 },
  "(": { code: HID.K9, shifted: true },
  "0": { code: HID.K0 },
  ")": { code: HID.K0, shifted: true },
  "-": { code: HID.MINUS },
  _: { code: HID.MINUS, shifted: true },
  "=": { code: HID.EQUAL },
  "+": { code: HID.EQUAL, shifted: true },
  "[": { code: HID.LEFTBRACE },
  "{": { code: HID.LEFTBRACE, shifted: true },
  "]": { code: HID.RIGHTBRACE },
  "}": { code: HID.RIGHTBRACE, shifted: true },
  "\\": { code: HID.BACKSLASH },
  "|": { code: HID.BACKSLASH, shifted: true },
  ";": { code: HID.SEMICOLON },
  ":": { code: HID.SEMICOLON, shifted: true },
  "'": { code: HID.APOSTROPHE },
  '"': { code: HID.APOSTROPHE, shifted: true },
  "`": { code: HID.GRAVE },
  "~": { code: HID.GRAVE, shifted: true },
  ",": { code: HID.COMMA },
  "<": { code: HID.COMMA, shifted: true },
  ".": { code: HID.DOT },
  ">": { code: HID.DOT, shifted: true },
  "/": { code: HID.SLASH },
  "?": { code: HID.SLASH, shifted: true },
  " ": { code: HID.SPACE },
};

export function selectKeyboardMode(
  displayWidth: number,
  floating: boolean,
): KeyboardFormFactor {
  if (floating && displayWidth >= 640) return "ipados-floating";
  if (displayWidth < 640) return "ios-compact";
  if (displayWidth < 900) return "ipados-regular";
  return "ipados-wide";
}

export function computeKeyboardBounds(
  displayWidth: number,
  displayHeight: number,
  floating = false,
  floatOrigin?: { x: number; y: number } | null,
): KeyboardBounds {
  const dw = Math.max(320, Math.round(displayWidth));
  const dh = Math.max(420, Math.round(displayHeight));
  const mode = selectKeyboardMode(dw, floating);

  if (mode === "ipados-floating") {
    const width = Math.min(352, dw - 24);
    const height = 282;
    const defX = Math.max(12, dw - width - 24);
    const defY = Math.max(40, dh - height - 32);
    const x = Math.max(8, Math.min(dw - width - 8, Math.round(floatOrigin?.x ?? defX)));
    const y = Math.max(36, Math.min(dh - height - 8, Math.round(floatOrigin?.y ?? defY)));
    return { x, y, width, height, cornerRadius: 22, mode };
  }

  if (mode === "ios-compact") {
    const width = dw;
    const height = Math.min(368, Math.max(276, Math.round(dh * 0.325)));
    return { x: 0, y: dh - height, width, height, cornerRadius: 0, mode };
  }

  if (mode === "ipados-regular") {
    const width = dw;
    const height = Math.min(278, Math.max(248, Math.round(dh * 0.32)));
    return { x: 0, y: dh - height, width, height, cornerRadius: 0, mode };
  }

  // ipados-wide (iPadOS Pro 12.9" / Desktop Widescreen 5-row full keyboard)
  const width = Math.min(dw - 24, 980);
  const height = Math.min(308, Math.max(276, Math.round(dh * 0.38)));
  const x = Math.max(12, Math.floor((dw - width) / 2));
  const y = Math.max(40, dh - height - 8);
  return { x, y, width, height, cornerRadius: 18, mode };
}

// ---- QuickType Predictive Suggestions ---------------------------------------

const DICTIONARY = [
  "the",
  "that",
  "this",
  "thanks",
  "hello",
  "help",
  "here",
  "home",
  "world",
  "with",
  "what",
  "where",
  "when",
  "ewokos",
  "terminal",
  "keyboard",
  "settings",
  "finder",
  "desktop",
  "clear",
  "echo",
  "exit",
  "cat",
  "pwd",
  "ls",
  "cd",
  "mkdir",
  "touch",
  "uname",
  "ps",
  "please",
  "good",
  "great",
  "apple",
  "ipad",
  "iphone",
  "open",
  "close",
  "music",
  "video",
  "weather",
];

function computeSuggestions(prefix: string): [string, string, string] {
  const clean = prefix.trim().toLowerCase();
  if (!clean) return ["I", "The", "ls"];
  const matches = DICTIONARY.filter((w) => w.startsWith(clean) && w !== clean);
  const out: string[] = [];
  for (const w of matches) {
    if (out.length >= 3) break;
    out.push(
      prefix[0] && prefix[0] === prefix[0].toUpperCase() && prefix[0] !== prefix[0].toLowerCase()
        ? w[0].toUpperCase() + w.slice(1)
        : w,
    );
  }
  const fallbacks = [prefix, `${prefix}s`, `${prefix}ed`];
  for (const fb of fallbacks) {
    if (out.length >= 3) break;
    if (!out.includes(fb)) out.push(fb);
  }
  return [out[0] ?? "I", out[1] ?? "The", out[2] ?? "ls"];
}

// ---- Vector SF-Symbol-Style Icons -------------------------------------------

const svgIcon = (inner: string, color: string, viewBox = "0 0 24 24") =>
  `data:image/svg+xml,${encodeURIComponent(
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="${viewBox}" fill="none" stroke="${color}" stroke-width="1.85" stroke-linecap="round" stroke-linejoin="round">${inner}</svg>`,
  )}`;

const iconShiftOutline = (c: string) =>
  svgIcon(`<path d="M12 4.5 4.8 12.2h4.2v6.3h6v-6.3h4.2L12 4.5Z"/>`, c);

const iconShiftFilled = (c: string) =>
  svgIcon(`<path d="M12 4.5 4.8 12.2h4.2v6.3h6v-6.3h4.2L12 4.5Z" fill="${c}"/>`, c);

const iconCapsLock = (c: string) =>
  svgIcon(
    `<path d="M12 3.8 5.2 11h4v5.2h5.6V11h4L12 3.8Z" fill="${c}"/><rect x="8.8" y="19" width="6.4" height="2" rx="1" fill="${c}" stroke="none"/>`,
    c,
  );

const iconBackspace = (c: string) =>
  svgIcon(
    `<path d="M9.4 5.5H19.5A2 2 0 0 1 21.5 7.5v9a2 2 0 0 1-2 2H9.4a2 2 0 0 1-1.5-.7L3 12l4.9-5.8a2 2 0 0 1 1.5-.7Z"/><path d="m12.2 9.5 4.6 5M16.8 9.5l-4.6 5"/>`,
    c,
  );

const iconReturn = (c: string) =>
  svgIcon(`<path d="M19 6.5v5a2 2 0 0 1-2 2H6.2"/><path d="m9.8 9.8-3.8 3.7 3.8 3.7"/>`, c);

const iconTab = (c: string) =>
  svgIcon(`<path d="M4.5 12h12"/><path d="m12.5 8 4 4-4 4"/><path d="M19.5 7.5v9"/>`, c);

const iconGlobe = (c: string) =>
  svgIcon(
    `<circle cx="12" cy="12" r="8.5"/><ellipse cx="12" cy="12" rx="3.8" ry="8.5"/><path d="M3.8 9.2h16.4M3.8 14.8h16.4"/>`,
    c,
  );

const iconDismissKeyboard = (c: string) =>
  svgIcon(
    `<rect x="3" y="4.5" width="18" height="10.5" rx="2"/><path d="M6.5 8h1.5M10 8h1.5M13.5 8h1.5M17 8h.5M7 11.5h10"/><path d="m9.2 18.2 2.8 2.6 2.8-2.6"/>`,
    c,
  );

const iconFloatToggle = (c: string, floating: boolean) =>
  floating
    ? svgIcon(
        `<rect x="3" y="10" width="18" height="9.5" rx="2"/><path d="M7 14h2M11 14h2M15 14h2M12 4.5v4M9.5 6.5 12 9l2.5-2.5"/>`,
        c,
      )
    : svgIcon(
        `<rect x="6" y="6.5" width="12" height="8.5" rx="2"/><path d="M9 10.5h6M4 19h16"/>`,
        c,
      );

const iconUndo = (c: string) =>
  svgIcon(`<path d="M8.5 8.5 4.5 12l4 3.5"/><path d="M5 12h9.5a4.5 4.5 0 0 1 0 9H12"/>`, c);

const iconRedo = (c: string) =>
  svgIcon(`<path d="m15.5 8.5 4 3.5-4 3.5"/><path d="M19 12H9.5a4.5 4.5 0 0 0 0 9H12"/>`, c);

const iconChevronLeft = (c: string) => svgIcon(`<path d="m14.5 6.5-5.5 5.5 5.5 5.5"/>`, c);
const iconChevronRight = (c: string) => svgIcon(`<path d="m9.5 6.5 5.5 5.5-5.5 5.5"/>`, c);
const iconChevronUp = (c: string) => svgIcon(`<path d="m6.5 14.5 5.5-5.5 5.5 5.5"/>`, c);
const iconChevronDown = (c: string) => svgIcon(`<path d="m6.5 9.5 5.5 5.5 5.5-5.5"/>`, c);

// ---- Host Input Dispatch Helpers --------------------------------------------

function sendHidKey(keycode: number, modifiers = 0, ascii = 0): void {
  void host
    .call("ewok.input.key", { keycode, modifiers, ascii, tap: true })
    .catch(() => {});
}

function sendTextCommit(text: string): void {
  if (!text) return;
  void host.call("ewok.input.text", { text }).catch(() => {});
}

function sendCharacter(ch: string, extraMods = 0): void {
  if (!ch) return;
  const lower = ch.toLowerCase();
  const isUpper = ch >= "A" && ch <= "Z";
  const mapped = CHAR_TO_HID[ch] ?? CHAR_TO_HID[lower];
  const codeByte = ch.charCodeAt(0);
  const isAsciiPrintable = ch.length === 1 && codeByte >= 0x20 && codeByte < 0x7f;

  // When Ctrl or Alt/Opt is armed (e.g. Ctrl+C in Terminal), suppress printable
  // ASCII text so Terminal / apps treat it strictly as a control shortcut.
  if ((extraMods & (MOD.CTRL | MOD.ALT | MOD.META)) !== 0 && mapped) {
    const mods = extraMods | (isUpper || mapped.shifted ? MOD.SHIFT : 0);
    sendHidKey(mapped.code, mods, 0);
    return;
  }

  if (mapped && isAsciiPrintable) {
    const mods = extraMods | (isUpper || mapped.shifted ? MOD.SHIFT : 0);
    sendHidKey(mapped.code, mods, codeByte);
    return;
  }

  sendTextCommit(ch);
}

// ---- Multi-Language Visual Keycap Maps (Physical QWERTY -> Localized Cap) ---

const LAYOUT_KEYCAPS: Record<string, Record<string, [string, string]>> = {
  azerty: {
    q: ["a", "A"], w: ["z", "Z"], a: ["q", "Q"], z: ["w", "W"], m: [",", "?"],
    ";": ["m", "M"], ",": [";", "."], ".": [":", "/"], "/": ["!", "§"],
  },
  qwertz: {
    y: ["z", "Z"], z: ["y", "Y"], "[": ["ü", "Ü"], ";": ["ö", "Ö"], "'": ["ä", "Ä"],
    "-": ["ß", "?"],
  },
  jcuken: {
    q: ["й", "Й"], w: ["ц", "Ц"], e: ["у", "У"], r: ["к", "К"], t: ["е", "Е"],
    y: ["н", "Н"], u: ["г", "Г"], i: ["ш", "Ш"], o: ["щ", "Щ"], p: ["з", "З"],
    "[": ["х", "Х"], "]": ["ъ", "Ъ"],
    a: ["ф", "Ф"], s: ["ы", "Ы"], d: ["в", "В"], f: ["а", "А"], g: ["п", "П"],
    h: ["р", "Р"], j: ["о", "О"], k: ["л", "Л"], l: ["д", "Д"], ";": ["ж", "Ж"], "'": ["э", "Э"],
    z: ["я", "Я"], x: ["ч", "Ч"], c: ["с", "С"], v: ["м", "М"], b: ["и", "И"],
    n: ["т", "Т"], m: ["ь", "Ь"], ",": ["б", "Б"], ".": ["ю", "Ю"], "/": [".", ","],
  },
  "2bulsik": {
    q: ["ㅂ", "ㅃ"], w: ["ㅈ", "ㅉ"], e: ["ㄷ", "ㄸ"], r: ["ㄱ", "ㄲ"], t: ["ㅅ", "ㅆ"],
    y: ["ㅛ", "ㅛ"], u: ["ㅕ", "ㅕ"], i: ["ㅑ", "ㅑ"], o: ["ㅐ", "ㅒ"], p: ["ㅔ", "ㅖ"],
    a: ["ㅁ", "ㅁ"], s: ["ㄴ", "ㄴ"], d: ["ㅇ", "ㅇ"], f: ["ㄹ", "ㄹ"], g: ["ㅎ", "ㅎ"],
    h: ["ㅗ", "ㅗ"], j: ["ㅓ", "ㅓ"], k: ["ㅏ", "ㅏ"], l: ["ㅣ", "ㅣ"],
    z: ["ㅋ", "ㅋ"], x: ["ㅌ", "ㅌ"], c: ["ㅊ", "ㅊ"], v: ["ㅍ", "ㅍ"], b: ["ㅠ", "ㅠ"],
    n: ["ㅜ", "ㅜ"], m: ["ㅡ", "ㅡ"],
  },
};

function localizedCap(layout: string, base: string, shifted: boolean): string | null {
  const table = LAYOUT_KEYCAPS[layout];
  if (!table) return null;
  const entry = table[base.toLowerCase()];
  if (!entry) return null;
  return shifted ? entry[1] : entry[0];
}

// ---- Key Specification Types ------------------------------------------------

type KeyActionKind =
  | "char"
  | "shift"
  | "caps"
  | "backspace"
  | "return"
  | "tab"
  | "space"
  | "esc"
  | "ctrl"
  | "alt"
  | "page-numbers"
  | "page-symbols"
  | "page-alpha"
  | "emoji"
  | "dismiss"
  | "left"
  | "right"
  | "up"
  | "down";

interface KeyDef {
  id: string;
  kind: KeyActionKind;
  label?: string;
  alt?: string;
  flex?: number;
  variant?: "key" | "mod" | "accent";
}

interface KeyboardPalette {
  shellBg: string;
  shellBorder: string;
  barBg: string;
  divider: string;
  keyBg: string;
  keyPressedBg: string;
  keyShadow: string;
  modBg: string;
  modActiveBg: string;
  accentBg: string;
  fg: string;
  fgAlt: string;
  fgActive: string;
  pillBg: string;
  accent: string;
  grabber: string;
  isPixel: boolean;
}

function resolveKeyboardPalette(tok: ThemeTokens): KeyboardPalette {
  const isLight = tok["--is-light"];
  const isPixel = tok["--is-pixel"];
  if (isPixel) {
    return {
      shellBg: "rgba(3, 18, 7, 0.96)",
      shellBorder: "rgba(0, 255, 65, 0.36)",
      barBg: "rgba(4, 24, 9, 0.92)",
      divider: "rgba(0, 255, 65, 0.20)",
      keyBg: "rgba(8, 44, 16, 0.94)",
      keyPressedBg: "#00FF41",
      keyShadow: "rgba(0, 0, 0, 0.65)",
      modBg: "rgba(5, 30, 12, 0.94)",
      modActiveBg: "#00FF41",
      accentBg: "#00FF41",
      fg: "#00FF41",
      fgAlt: "rgba(0, 255, 65, 0.52)",
      fgActive: "#021006",
      pillBg: "rgba(0, 255, 65, 0.14)",
      accent: "#00FF41",
      grabber: "rgba(0, 255, 65, 0.48)",
      isPixel: true,
    };
  }
  if (isLight) {
    return {
      shellBg: "rgba(209, 213, 220, 0.92)",
      shellBorder: "rgba(15, 23, 42, 0.14)",
      barBg: "rgba(218, 222, 229, 0.90)",
      divider: "rgba(15, 23, 42, 0.12)",
      keyBg: "rgba(255, 255, 255, 0.97)",
      keyPressedBg: "rgba(226, 232, 240, 0.98)",
      keyShadow: "rgba(0, 0, 0, 0.28)",
      modBg: "rgba(172, 179, 191, 0.94)",
      modActiveBg: "#FFFFFF",
      accentBg: "#007AFF",
      fg: "#0F172A",
      fgAlt: "rgba(15, 23, 42, 0.46)",
      fgActive: "#0F172A",
      pillBg: "rgba(15, 23, 42, 0.08)",
      accent: "#007AFF",
      grabber: "rgba(15, 23, 42, 0.30)",
      isPixel: false,
    };
  }
  return {
    shellBg: "rgba(28, 30, 36, 0.88)",
    shellBorder: "rgba(255, 255, 255, 0.15)",
    barBg: "rgba(38, 41, 49, 0.82)",
    divider: "rgba(255, 255, 255, 0.11)",
    keyBg: "rgba(255, 255, 255, 0.25)",
    keyPressedBg: "rgba(255, 255, 255, 0.46)",
    keyShadow: "rgba(0, 0, 0, 0.48)",
    modBg: "rgba(255, 255, 255, 0.12)",
    modActiveBg: "rgba(248, 250, 252, 0.96)",
    accentBg: "#0A84FF",
    fg: "#FFFFFF",
    fgAlt: "rgba(255, 255, 255, 0.48)",
    fgActive: "#0F172A",
    pillBg: "rgba(255, 255, 255, 0.12)",
    accent: "#0A84FF",
    grabber: "rgba(255, 255, 255, 0.36)",
    isPixel: false,
  };
}

// ---- Layout Tables ----------------------------------------------------------

const IOS_ALPHA_ROWS: KeyDef[][] = [
  ["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"].map((c) => ({
    id: `ios-${c}`,
    kind: "char",
    label: c,
  })),
  ["a", "s", "d", "f", "g", "h", "j", "k", "l"].map((c) => ({
    id: `ios-${c}`,
    kind: "char",
    label: c,
  })),
  [
    { id: "ios-shift", kind: "shift", flex: 1.38, variant: "mod" },
    ...["z", "x", "c", "v", "b", "n", "m"].map(
      (c): KeyDef => ({ id: `ios-${c}`, kind: "char", label: c }),
    ),
    { id: "ios-bs", kind: "backspace", flex: 1.38, variant: "mod" },
  ],
  [
    { id: "ios-123", kind: "page-numbers", label: "123", flex: 1.45, variant: "mod" },
    { id: "ios-emoji", kind: "emoji", flex: 1.15, variant: "mod" },
    { id: "ios-space", kind: "space", label: "space", flex: 4.9, variant: "key" },
    { id: "ios-ret", kind: "return", label: "return", flex: 2.35, variant: "mod" },
  ],
];

const IOS_NUM_ROWS: KeyDef[][] = [
  ["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"].map((c) => ({
    id: `num-${c}`,
    kind: "char",
    label: c,
  })),
  ["-", "/", ":", ";", "(", ")", "$", "&", "@", '"'].map((c, i) => ({
    id: `num-r2-${i}`,
    kind: "char",
    label: c,
  })),
  [
    { id: "num-sym", kind: "page-symbols", label: "#+=", flex: 1.42, variant: "mod" },
    ...[".", ",", "?", "!", "'"].map(
      (c, i): KeyDef => ({ id: `num-r3-${i}`, kind: "char", label: c, flex: 1.4 }),
    ),
    { id: "num-bs", kind: "backspace", flex: 1.42, variant: "mod" },
  ],
  [
    { id: "num-abc", kind: "page-alpha", label: "ABC", flex: 1.45, variant: "mod" },
    { id: "num-emoji", kind: "emoji", flex: 1.15, variant: "mod" },
    { id: "num-space", kind: "space", label: "space", flex: 4.9, variant: "key" },
    { id: "num-ret", kind: "return", label: "return", flex: 2.35, variant: "mod" },
  ],
];

const IOS_SYM_ROWS: KeyDef[][] = [
  ["[", "]", "{", "}", "#", "%", "^", "*", "+", "="].map((c, i) => ({
    id: `sym-r1-${i}`,
    kind: "char",
    label: c,
  })),
  ["_", "\\", "|", "~", "<", ">", "€", "£", "¥", "•"].map((c, i) => ({
    id: `sym-r2-${i}`,
    kind: "char",
    label: c,
  })),
  [
    { id: "sym-num", kind: "page-numbers", label: "123", flex: 1.42, variant: "mod" },
    ...[".", ",", "?", "!", "'"].map(
      (c, i): KeyDef => ({ id: `sym-r3-${i}`, kind: "char", label: c, flex: 1.4 }),
    ),
    { id: "sym-bs", kind: "backspace", flex: 1.42, variant: "mod" },
  ],
  [
    { id: "sym-abc", kind: "page-alpha", label: "ABC", flex: 1.45, variant: "mod" },
    { id: "sym-emoji", kind: "emoji", flex: 1.15, variant: "mod" },
    { id: "sym-space", kind: "space", label: "space", flex: 4.9, variant: "key" },
    { id: "sym-ret", kind: "return", label: "return", flex: 2.35, variant: "mod" },
  ],
];

const IPAD_REG_ALPHA_ROWS: KeyDef[][] = [
  [
    { id: "ir-tab", kind: "tab", label: "tab", flex: 1.25, variant: "mod" },
    ...(
      [
        ["q", "1"],
        ["w", "2"],
        ["e", "3"],
        ["r", "4"],
        ["t", "5"],
        ["y", "6"],
        ["u", "7"],
        ["i", "8"],
        ["o", "9"],
        ["p", "0"],
      ] as const
    ).map(([c, alt]): KeyDef => ({ id: `ir-${c}`, kind: "char", label: c, alt })),
    { id: "ir-bs", kind: "backspace", flex: 1.45, variant: "mod" },
  ],
  [
    { id: "ir-caps", kind: "caps", flex: 1.42, variant: "mod" },
    ...(
      [
        ["a", "@"],
        ["s", "#"],
        ["d", "$"],
        ["f", "&"],
        ["g", "*"],
        ["h", "("],
        ["j", ")"],
        ["k", "'"],
        ["l", '"'],
      ] as const
    ).map(([c, alt]): KeyDef => ({ id: `ir-${c}`, kind: "char", label: c, alt })),
    { id: "ir-ret", kind: "return", label: "return", flex: 1.78, variant: "mod" },
  ],
  [
    { id: "ir-shl", kind: "shift", flex: 1.32, variant: "mod" },
    ...(
      [
        ["z", "%"],
        ["x", "-"],
        ["c", "+"],
        ["v", "="],
        ["b", "/"],
        ["n", ";"],
        ["m", ":"],
        [",", "!"],
        [".", "?"],
      ] as const
    ).map(([c, alt], i): KeyDef => ({ id: `ir-r3-${i}`, kind: "char", label: c, alt })),
    { id: "ir-shr", kind: "shift", flex: 1.32, variant: "mod" },
  ],
  [
    { id: "ir-123", kind: "page-numbers", label: ".?123", flex: 1.35, variant: "mod" },
    { id: "ir-emoji", kind: "emoji", flex: 0.95, variant: "mod" },
    { id: "ir-ctrl", kind: "ctrl", label: "ctrl", flex: 1.0, variant: "mod" },
    { id: "ir-space", kind: "space", label: "space", flex: 5.5, variant: "key" },
    { id: "ir-left", kind: "left", flex: 0.85, variant: "mod" },
    { id: "ir-right", kind: "right", flex: 0.85, variant: "mod" },
    { id: "ir-123r", kind: "page-numbers", label: ".?123", flex: 1.2, variant: "mod" },
    { id: "ir-hide", kind: "dismiss", flex: 1.05, variant: "mod" },
  ],
];

const IPAD_REG_NUM_ROWS: KeyDef[][] = [
  [
    { id: "irn-tab", kind: "tab", label: "tab", flex: 1.25, variant: "mod" },
    ...["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"].map(
      (c): KeyDef => ({ id: `irn-${c}`, kind: "char", label: c }),
    ),
    { id: "irn-bs", kind: "backspace", flex: 1.45, variant: "mod" },
  ],
  [
    { id: "irn-sym", kind: "page-symbols", label: "#+=", flex: 1.42, variant: "mod" },
    ...["@", "#", "$", "&", "*", "(", ")", "'", '"'].map(
      (c, i): KeyDef => ({ id: `irn-r2-${i}`, kind: "char", label: c }),
    ),
    { id: "irn-ret", kind: "return", label: "return", flex: 1.78, variant: "mod" },
  ],
  [
    { id: "irn-syml", kind: "page-symbols", label: "#+=", flex: 1.32, variant: "mod" },
    ...["%", "-", "+", "=", "/", ";", ":", "!", "?"].map(
      (c, i): KeyDef => ({ id: `irn-r3-${i}`, kind: "char", label: c }),
    ),
    { id: "irn-symr", kind: "page-symbols", label: "#+=", flex: 1.32, variant: "mod" },
  ],
  [
    { id: "irn-abc", kind: "page-alpha", label: "ABC", flex: 1.35, variant: "mod" },
    { id: "irn-emoji", kind: "emoji", flex: 0.95, variant: "mod" },
    { id: "irn-ctrl", kind: "ctrl", label: "ctrl", flex: 1.0, variant: "mod" },
    { id: "irn-space", kind: "space", label: "space", flex: 5.5, variant: "key" },
    { id: "irn-left", kind: "left", flex: 0.85, variant: "mod" },
    { id: "irn-right", kind: "right", flex: 0.85, variant: "mod" },
    { id: "irn-abcr", kind: "page-alpha", label: "ABC", flex: 1.2, variant: "mod" },
    { id: "irn-hide", kind: "dismiss", flex: 1.05, variant: "mod" },
  ],
];

const IPAD_REG_SYM_ROWS: KeyDef[][] = [
  [
    { id: "irs-tab", kind: "tab", label: "tab", flex: 1.25, variant: "mod" },
    ...["[", "]", "{", "}", "#", "%", "^", "*", "+", "="].map(
      (c, i): KeyDef => ({ id: `irs-r1-${i}`, kind: "char", label: c }),
    ),
    { id: "irs-bs", kind: "backspace", flex: 1.45, variant: "mod" },
  ],
  [
    { id: "irs-num", kind: "page-numbers", label: "123", flex: 1.42, variant: "mod" },
    ...["_", "\\", "|", "~", "<", ">", "€", "£", "¥"].map(
      (c, i): KeyDef => ({ id: `irs-r2-${i}`, kind: "char", label: c }),
    ),
    { id: "irs-ret", kind: "return", label: "return", flex: 1.78, variant: "mod" },
  ],
  [
    { id: "irs-numl", kind: "page-numbers", label: "123", flex: 1.32, variant: "mod" },
    ...["`", "•", "°", "—", "…", ",", ".", "!", "?"].map(
      (c, i): KeyDef => ({ id: `irs-r3-${i}`, kind: "char", label: c }),
    ),
    { id: "irs-numr", kind: "page-numbers", label: "123", flex: 1.32, variant: "mod" },
  ],
  [
    { id: "irs-abc", kind: "page-alpha", label: "ABC", flex: 1.35, variant: "mod" },
    { id: "irs-emoji", kind: "emoji", flex: 0.95, variant: "mod" },
    { id: "irs-ctrl", kind: "ctrl", label: "ctrl", flex: 1.0, variant: "mod" },
    { id: "irs-space", kind: "space", label: "space", flex: 5.5, variant: "key" },
    { id: "irs-left", kind: "left", flex: 0.85, variant: "mod" },
    { id: "irs-right", kind: "right", flex: 0.85, variant: "mod" },
    { id: "irs-abcr", kind: "page-alpha", label: "ABC", flex: 1.2, variant: "mod" },
    { id: "irs-hide", kind: "dismiss", flex: 1.05, variant: "mod" },
  ],
];

const IPAD_WIDE_ROWS: KeyDef[][] = [
  [
    ...(
      [
        ["`", "~"],
        ["1", "!"],
        ["2", "@"],
        ["3", "#"],
        ["4", "$"],
        ["5", "%"],
        ["6", "^"],
        ["7", "&"],
        ["8", "*"],
        ["9", "("],
        ["0", ")"],
        ["-", "_"],
        ["=", "+"],
      ] as const
    ).map(([c, alt], i): KeyDef => ({ id: `iw-r1-${i}`, kind: "char", label: c, alt })),
    { id: "iw-bs", kind: "backspace", flex: 1.65, variant: "mod" },
  ],
  [
    { id: "iw-tab", kind: "tab", label: "tab", flex: 1.48, variant: "mod" },
    ...["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"].map(
      (c): KeyDef => ({ id: `iw-${c}`, kind: "char", label: c }),
    ),
    { id: "iw-lb", kind: "char", label: "[", alt: "{" },
    { id: "iw-rb", kind: "char", label: "]", alt: "}" },
    { id: "iw-bsl", kind: "char", label: "\\", alt: "|", flex: 1.18 },
  ],
  [
    { id: "iw-caps", kind: "caps", flex: 1.75, variant: "mod" },
    ...["a", "s", "d", "f", "g", "h", "j", "k", "l"].map(
      (c): KeyDef => ({ id: `iw-${c}`, kind: "char", label: c }),
    ),
    { id: "iw-semi", kind: "char", label: ";", alt: ":" },
    { id: "iw-apos", kind: "char", label: "'", alt: '"' },
    { id: "iw-ret", kind: "return", label: "return", flex: 1.9, variant: "mod" },
  ],
  [
    { id: "iw-shl", kind: "shift", flex: 2.25, variant: "mod" },
    ...["z", "x", "c", "v", "b", "n", "m"].map(
      (c): KeyDef => ({ id: `iw-${c}`, kind: "char", label: c }),
    ),
    { id: "iw-comma", kind: "char", label: ",", alt: "<" },
    { id: "iw-dot", kind: "char", label: ".", alt: ">" },
    { id: "iw-slash", kind: "char", label: "/", alt: "?" },
    { id: "iw-shr", kind: "shift", flex: 2.25, variant: "mod" },
  ],
  [
    { id: "iw-123", kind: "page-symbols", label: ".?123", flex: 1.28, variant: "mod" },
    { id: "iw-ctrl", kind: "ctrl", label: "ctrl", flex: 1.12, variant: "mod" },
    { id: "iw-alt", kind: "alt", label: "opt", flex: 1.08, variant: "mod" },
    { id: "iw-emoji", kind: "emoji", flex: 1.06, variant: "mod" },
    { id: "iw-space", kind: "space", label: "space", flex: 5.8, variant: "key" },
    { id: "iw-left", kind: "left", flex: 0.92, variant: "mod" },
    { id: "iw-up", kind: "up", flex: 0.88, variant: "mod" },
    { id: "iw-down", kind: "down", flex: 0.88, variant: "mod" },
    { id: "iw-right", kind: "right", flex: 0.92, variant: "mod" },
    { id: "iw-hide", kind: "dismiss", flex: 1.18, variant: "mod" },
  ],
];

const EMOJI_ROWS: string[][] = [
  ["😀", "😂", "😊", "😍", "🤔", "😎", "🥳", "😭", "👍", "🙏"],
  ["❤️", "🔥", "✨", "🎉", "🚀", "💡", "⚡", "✅", "❌", "⭐"],
  ["💻", "📱", "⌨️", "🖥️", "🎵", "🎬", "📷", "📁", "🔍", "⚙️"],
];

function rowsFor(mode: KeyboardFormFactor, page: KeyboardPage): KeyDef[][] {
  if (mode === "ios-compact" || mode === "ipados-floating") {
    if (page === "numbers") return IOS_NUM_ROWS;
    if (page === "symbols") return IOS_SYM_ROWS;
    return IOS_ALPHA_ROWS;
  }
  if (mode === "ipados-regular") {
    if (page === "numbers") return IPAD_REG_NUM_ROWS;
    if (page === "symbols") return IPAD_REG_SYM_ROWS;
    return IPAD_REG_ALPHA_ROWS;
  }
  if (page === "symbols") return IPAD_REG_SYM_ROWS;
  return IPAD_WIDE_ROWS;
}

type PointerEventLike = {
  position?: { y?: number };
  touches?: Array<{ position?: { y?: number } }>;
};

function readEventY(ev?: PointerEventLike): number | null {
  if (ev?.position && typeof ev.position.y === "number") return ev.position.y;
  const t0 = ev?.touches?.[0];
  if (t0?.position && typeof t0.position.y === "number") return t0.position.y;
  return null;
}

// ---- Fine-Grained Key Button Component (stable across taps & shift toggles) -

interface KeyButtonProps {
  keyDef: KeyDef;
  mode: KeyboardFormFactor;
  keyHeight: number;
  radius: number;
  palette: () => KeyboardPalette;
  shiftState: () => "off" | "once" | "caps";
  ctrlArmed: () => boolean;
  altArmed: () => boolean;
  page: () => KeyboardPage;
  pressedId: () => string | null;
  onKeyDown: (k: KeyDef, y: number | null) => void;
  onKeyMove: (k: KeyDef, y: number | null) => void;
  onKeyUp: (k: KeyDef) => void;
  onKeyCancel: (k: KeyDef) => void;
}

function KeyButton(p: KeyButtonProps) {
  const k = p.keyDef;
  const compact = p.mode === "ios-compact" || p.mode === "ipados-floating";
  const isWide = p.mode === "ipados-wide";
  const iconSize = compact ? 17 : 18;

  const isPressed = () => p.pressedId() === k.id;
  const isUpper = () => p.shiftState() !== "off";
  const isModBlue = () =>
    (k.kind === "ctrl" && p.ctrlArmed()) ||
    (k.kind === "alt" && p.altArmed()) ||
    (k.kind === "emoji" && p.page() === "emoji");
  const isModWhite = () =>
    (k.kind === "shift" && p.shiftState() !== "off") ||
    (k.kind === "caps" && p.shiftState() === "caps");

  const bg = () => {
    const pal = p.palette();
    if (isPressed()) return pal.keyPressedBg;
    if (isModBlue()) return pal.accentBg;
    if (isModWhite()) return pal.modActiveBg;
    if (k.variant === "accent") return pal.accentBg;
    if (k.variant === "mod") return pal.modBg;
    return pal.keyBg;
  };

  const fgColor = () => {
    const pal = p.palette();
    if (isPressed() && pal.isPixel) return pal.fgActive;
    if (isModBlue()) return pal.isPixel ? pal.fgActive : "#FFFFFF";
    if (isModWhite()) return pal.fgActive;
    if (k.variant === "accent") return "#FFFFFF";
    return pal.fg;
  };

  const a11yLabel = () => {
    if (k.kind === "char") {
      const base = k.label ?? "";
      const isLetter = base.length === 1 && base >= "a" && base <= "z";
      const ch = isLetter
        ? isUpper()
          ? base.toUpperCase()
          : base
        : isWide && p.shiftState() === "once" && k.alt
          ? k.alt
          : base;
      return `Key ${ch}`;
    }
    if (k.kind === "space") return "Key Space";
    if (k.kind === "return") return "Key Return";
    if (k.kind === "backspace") return "Key Backspace";
    if (k.kind === "shift") return "Key Shift";
    if (k.kind === "caps") return "Key Caps Lock";
    if (k.kind === "tab") return "Key Tab";
    if (k.kind === "ctrl") return "Key Control";
    if (k.kind === "alt") return "Key Option";
    if (k.kind === "emoji") return "Key Emoji";
    if (k.kind === "dismiss") return "Dismiss Keyboard";
    if (k.kind === "page-numbers") return "Key Numbers 123";
    if (k.kind === "page-symbols") return "Key Symbols";
    if (k.kind === "page-alpha") return "Key Letters ABC";
    return `Key ${k.kind}`;
  };

  const renderGlyph = () => {
    const c = fgColor();
    const pal = p.palette();

    if (k.kind === "shift") {
      const sh = p.shiftState();
      const src =
        sh === "caps"
          ? iconCapsLock(c)
          : sh === "once"
            ? iconShiftFilled(c)
            : iconShiftOutline(c);
      return <Image src={src} style={{ width: iconSize, height: iconSize }} />;
    }
    if (k.kind === "caps") {
      const capsOn = p.shiftState() === "caps";
      return (
        <View style={{ flexDirection: "row", alignItems: "center", gap: 5 }}>
          <Image src={iconCapsLock(c)} style={{ width: 16, height: 16 }} />
          {isWide ? <Text style={{ fontSize: 12, fontWeight: "500", color: c }}>caps</Text> : null}
          {capsOn ? (
            <View style={{ width: 5, height: 5, borderRadius: 3, backgroundColor: "#30D158" }} />
          ) : null}
        </View>
      );
    }
    if (k.kind === "backspace") {
      return <Image src={iconBackspace(c)} style={{ width: iconSize + 1, height: iconSize + 1 }} />;
    }
    if (k.kind === "return") {
      return (
        <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
          {!compact ? <Image src={iconReturn(c)} style={{ width: 15, height: 15 }} /> : null}
          <Text style={{ fontSize: 13, fontWeight: "500", color: c }}>return</Text>
        </View>
      );
    }
    if (k.kind === "tab") {
      return (
        <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
          <Image src={iconTab(c)} style={{ width: 15, height: 15 }} />
          {isWide ? <Text style={{ fontSize: 12, fontWeight: "500", color: c }}>tab</Text> : null}
        </View>
      );
    }
    if (k.kind === "emoji") {
      return <Image src={iconGlobe(c)} style={{ width: iconSize, height: iconSize }} />;
    }
    if (k.kind === "dismiss") {
      return (
        <Image src={iconDismissKeyboard(c)} style={{ width: iconSize + 1, height: iconSize + 1 }} />
      );
    }
    if (k.kind === "left") return <Image src={iconChevronLeft(c)} style={{ width: 16, height: 16 }} />;
    if (k.kind === "right") return <Image src={iconChevronRight(c)} style={{ width: 16, height: 16 }} />;
    if (k.kind === "up") return <Image src={iconChevronUp(c)} style={{ width: 15, height: 15 }} />;
    if (k.kind === "down") return <Image src={iconChevronDown(c)} style={{ width: 15, height: 15 }} />;

    if (k.kind === "char") {
      const base = k.label ?? "";
      const activeLayout = imeState().active.layout;
      const loc = localizedCap(activeLayout, base, isUpper());
      const isLetter = base.length === 1 && base >= "a" && base <= "z";
      const mainLabel = loc
        ? loc
        : isLetter
          ? isUpper()
            ? base.toUpperCase()
            : base
          : isWide && p.shiftState() === "once" && k.alt
            ? k.alt
            : base;
      const showSubLegend = Boolean(k.alt) && !compact && !loc;
      const subLabel =
        isWide && p.shiftState() === "once" && k.alt ? base : (k.alt ?? "");

      if (showSubLegend) {
        return (
          <View
            style={{
              flex: 1,
              width: "100%",
              alignItems: "center",
              justifyContent: "center",
              paddingTop: 2,
              paddingBottom: 2,
            }}
          >
            <Text style={{ fontSize: 9, fontWeight: "500", color: pal.fgAlt, lineHeight: 11 }}>
              {subLabel}
            </Text>
            <Text
              style={{
                fontSize: isWide ? 16 : 17,
                fontWeight: "400",
                color: c,
                lineHeight: 19,
              }}
            >
              {mainLabel}
            </Text>
          </View>
        );
      }
      return (
        <Text style={{ fontSize: compact ? 19 : 18, fontWeight: "400", color: c }}>
          {mainLabel}
        </Text>
      );
    }

    if (k.kind === "space") {
      const st = imeState();
      const label = st.active.kind === "passthrough" ? "space" : st.active.name;
      return <Text style={{ fontSize: 13, fontWeight: "500", color: c }}>{label}</Text>;
    }

    return <Text style={{ fontSize: 13, fontWeight: "500", color: c }}>{k.label ?? ""}</Text>;
  };

  return (
    <View
      accessible={true}
      role="button"
      accessibilityLabel={a11yLabel()}
      style={{
        flex: k.flex ?? 1,
        height: p.keyHeight,
        borderRadius: p.radius,
        backgroundColor: bg(),
        borderBottomWidth: 1,
        borderBottomColor: p.palette().keyShadow,
        alignItems: "center",
        justifyContent: "center",
      }}
      onPressDown={(ev?: PointerEventLike) => p.onKeyDown(k, readEventY(ev))}
      onMouseMove={(ev?: PointerEventLike) => p.onKeyMove(k, readEventY(ev))}
      onPressUp={() => p.onKeyUp(k)}
      onMouseLeave={() => p.onKeyCancel(k)}
    >
      {() => renderGlyph()}
    </View>
  );
}

// ---- Fine-Grained Top Bar (QuickType + iPadOS Shortcut Strip) ---------------

function KeyboardTopBar(p: {
  mode: () => KeyboardFormFactor;
  canFloat: () => boolean;
  floating: () => boolean;
  palette: () => KeyboardPalette;
  previewChar: () => string | null;
  wordPrefix: () => string;
  onSuggestion: (word: string) => void;
  onToggleFloat: () => void;
  onClose: () => void;
}) {
  return (
    <View
      style={{
        height: p.mode() === "ios-compact" || p.mode() === "ipados-floating" ? 34 : 36,
        flexDirection: "row",
        alignItems: "center",
        paddingHorizontal: p.mode() === "ios-compact" ? 6 : 10,
        gap: 6,
        backgroundColor: p.palette().barBg,
        borderBottomWidth: 1,
        borderBottomColor: p.palette().divider,
      }}
    >
      {/* Left Cluster: Input Source Language Pill + iPadOS Shortcuts */}
      {() => {
        const m = p.mode();
        const pal = p.palette();
        const st = imeState();
        const isImeActive = st.active.kind !== "passthrough";
        return (
          <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
            <View
              accessible={true}
              role="button"
              accessibilityLabel="Switch Input Source"
              style={{
                height: 26,
                paddingHorizontal: 8,
                borderRadius: 7,
                backgroundColor: isImeActive ? pal.accentBg : pal.pillBg,
                flexDirection: "row",
                alignItems: "center",
                gap: 4,
              }}
              onPress={() => cycleImeSource()}
            >
              <Text
                style={{
                  fontSize: 11,
                  fontWeight: "700",
                  color: isImeActive ? (pal.isPixel ? pal.fgActive : "#FFFFFF") : pal.fg,
                }}
              >
                {st.active.shortLabel}
              </Text>
            </View>
            {m !== "ios-compact" && m !== "ipados-floating" ? (
              <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
                <View
                  accessible={true}
                  role="button"
                  accessibilityLabel="Key Escape"
                  style={{
                    height: 26,
                    paddingHorizontal: 9,
                    borderRadius: 7,
                    backgroundColor: pal.pillBg,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                  onPress={() => sendHidKey(HID.ESC, 0, 0)}
                >
                  <Text style={{ fontSize: 11, fontWeight: "600", color: pal.fg }}>esc</Text>
                </View>
                <View
                  accessible={true}
                  role="button"
                  accessibilityLabel="Undo"
                  style={{
                    width: 28,
                    height: 26,
                    borderRadius: 7,
                    backgroundColor: pal.pillBg,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                  onPress={() => sendHidKey(HID.Z, MOD.META, 0)}
                >
                  <Image src={iconUndo(pal.fg)} style={{ width: 14, height: 14 }} />
                </View>
                <View
                  accessible={true}
                  role="button"
                  accessibilityLabel="Redo"
                  style={{
                    width: 28,
                    height: 26,
                    borderRadius: 7,
                    backgroundColor: pal.pillBg,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                  onPress={() => sendHidKey(HID.Z, MOD.META | MOD.SHIFT, 0)}
                >
                  <Image src={iconRedo(pal.fg)} style={{ width: 14, height: 14 }} />
                </View>
              </View>
            ) : null}
          </View>
        );
      }}

      {/* Center: IME Candidate Strip OR QuickType Predictive Suggestions / iOS Loupe */}
      <View
        style={{
          flex: 1,
          height: 28,
          flexDirection: "row",
          alignItems: "center",
          justifyContent: "center",
        }}
      >
        {() => {
          const pal = p.palette();
          const m = p.mode();
          const st = imeState();
          if (st.preedit.length > 0 || st.candidates.length > 0) {
            const maxCands = m === "ios-compact" || m === "ipados-floating" ? 5 : 7;
            const visibleCands = st.candidates.slice(0, maxCands);
            const selFg = pal.isPixel ? pal.fgActive : "#FFFFFF";
            return (
              <View
                style={{
                  flex: 1,
                  flexDirection: "row",
                  alignItems: "center",
                  gap: 4,
                  paddingHorizontal: 2,
                }}
              >
                {st.preedit ? (
                  <View
                    style={{
                      height: 24,
                      paddingHorizontal: 7,
                      borderRadius: 6,
                      backgroundColor: pal.pillBg,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    <Text
                      numberOfLines={1}
                      style={{ fontSize: 12, fontWeight: "600", color: pal.accent }}
                    >
                      {st.preedit}
                    </Text>
                  </View>
                ) : null}
                {visibleCands.map((cand, idx) => {
                  const active = idx === st.selectedIndex;
                  return (
                    <View
                      accessible={true}
                      role="button"
                      accessibilityLabel={`Candidate ${cand.text}`}
                      style={{
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 3,
                        height: 26,
                        paddingHorizontal: 7,
                        borderRadius: 6,
                        backgroundColor: active ? pal.accentBg : "transparent",
                      }}
                      onPress={() => pickImeCandidate(cand.index)}
                    >
                      <Text
                        numberOfLines={1}
                        style={{
                          fontSize: 14,
                          fontWeight: active ? "600" : "400",
                          color: active ? selFg : pal.fg,
                        }}
                      >
                        {cand.text}
                      </Text>
                    </View>
                  );
                })}
                {st.hasPrev || st.hasNext ? (
                  <View style={{ flexDirection: "row", alignItems: "center", gap: 2 }}>
                    <View
                      accessible={true}
                      role="button"
                      accessibilityLabel="IME Previous Page"
                      style={{
                        width: 22,
                        height: 24,
                        borderRadius: 5,
                        backgroundColor: pal.pillBg,
                        alignItems: "center",
                        justifyContent: "center",
                        opacity: st.hasPrev ? 1 : 0.35,
                      }}
                      onPress={() => st.hasPrev && pageImeCandidates(-1)}
                    >
                      <Text style={{ fontSize: 12, color: pal.fg }}>‹</Text>
                    </View>
                    <View
                      accessible={true}
                      role="button"
                      accessibilityLabel="IME Next Page"
                      style={{
                        width: 22,
                        height: 24,
                        borderRadius: 5,
                        backgroundColor: pal.pillBg,
                        alignItems: "center",
                        justifyContent: "center",
                        opacity: st.hasNext ? 1 : 0.35,
                      }}
                      onPress={() => st.hasNext && pageImeCandidates(1)}
                    >
                      <Text style={{ fontSize: 12, color: pal.fg }}>›</Text>
                    </View>
                  </View>
                ) : null}
              </View>
            );
          }

          const prev = p.previewChar();
          if (prev && (m === "ios-compact" || m === "ipados-floating")) {
            return (
              <View
                style={{
                  minWidth: 40,
                  height: 28,
                  paddingHorizontal: 14,
                  borderRadius: 9,
                  backgroundColor: pal.keyBg,
                  borderWidth: 1,
                  borderColor: pal.shellBorder,
                  alignItems: "center",
                  justifyContent: "center",
                }}
              >
                <Text style={{ fontSize: 18, fontWeight: "600", color: pal.fg }}>{prev}</Text>
              </View>
            );
          }
          const suggestions = computeSuggestions(p.wordPrefix());
          return (
            <View style={{ flex: 1, flexDirection: "row", alignItems: "center" }}>
              {suggestions.map((word, idx) => (
                <View
                  style={{
                    flex: 1,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "center",
                    height: 26,
                    borderLeftWidth: idx === 0 ? 0 : 1,
                    borderLeftColor: pal.divider,
                  }}
                >
                  <View
                    accessible={true}
                    role="button"
                    accessibilityLabel={`Suggestion ${word}`}
                    style={{
                      flex: 1,
                      height: 26,
                      borderRadius: 6,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                    onPress={() => p.onSuggestion(word)}
                  >
                    <Text
                      numberOfLines={1}
                      style={{
                        fontSize: 13,
                        fontWeight: idx === 0 ? "600" : "400",
                        color: pal.fg,
                      }}
                    >
                      {word}
                    </Text>
                  </View>
                </View>
              ))}
            </View>
          );
        }}
      </View>

      {/* Right iPadOS Actions: Float/Dock toggle + Close */}
      {() => {
        const m = p.mode();
        const pal = p.palette();
        if (m === "ios-compact") return null;
        return (
          <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
            {p.canFloat() ? (
              <View
                accessible={true}
                role="button"
                accessibilityLabel={p.floating() ? "Dock Keyboard" : "Float Keyboard"}
                style={{
                  width: 28,
                  height: 26,
                  borderRadius: 7,
                  backgroundColor: p.floating() ? pal.accentBg : pal.pillBg,
                  alignItems: "center",
                  justifyContent: "center",
                }}
                onPress={p.onToggleFloat}
              >
                <Image
                  src={iconFloatToggle(p.floating() ? "#FFFFFF" : pal.fg, p.floating())}
                  style={{ width: 15, height: 15 }}
                />
              </View>
            ) : null}
            <View
              accessible={true}
              role="button"
              accessibilityLabel="Close Keyboard"
              style={{
                width: 28,
                height: 26,
                borderRadius: 7,
                backgroundColor: pal.pillBg,
                alignItems: "center",
                justifyContent: "center",
              }}
              onPress={p.onClose}
            >
              <Image src={iconDismissKeyboard(pal.fg)} style={{ width: 15, height: 15 }} />
            </View>
          </View>
        );
      }}
    </View>
  );
}

// ---- Main Exported Component ------------------------------------------------

export function VirtualKeyboard(props: VirtualKeyboardProps) {
  initImeClient();

  const page = signal<KeyboardPage>("alpha");
  const shiftState = signal<"off" | "once" | "caps">("off");
  const ctrlArmed = signal(false);
  const altArmed = signal(false);
  const floating = signal(false);
  const floatPos = signal<{ x: number; y: number } | null>(null);
  const pressedId = signal<string | null>(null);
  const previewChar = signal<string | null>(null);
  const wordPrefix = signal("");

  let lastShiftTapAt = 0;
  let bsDelayTimer: ReturnType<typeof setTimeout> | null = null;
  let bsRepeatTimer: ReturnType<typeof setInterval> | null = null;
  let flickStartY: number | null = null;
  let flickTriggered = false;

  const stopBackspaceRepeat = () => {
    if (bsDelayTimer) {
      clearTimeout(bsDelayTimer);
      bsDelayTimer = null;
    }
    if (bsRepeatTimer) {
      clearInterval(bsRepeatTimer);
      bsRepeatTimer = null;
    }
  };

  cleanup(() => {
    stopBackspaceRepeat();
  });

  // Track floating keyboard drags via deskd's `ewok.window.moved` notification.
  host.on("ewok.window.moved", (ev: { window?: string; x?: number; y?: number }) => {
    if (ev?.window !== VIRTUAL_KEYBOARD_WIN_ID) return;
    if (typeof ev.x === "number" && typeof ev.y === "number") {
      floatPos.set({ x: ev.x, y: ev.y });
    }
  });

  const bounds = (): KeyboardBounds =>
    computeKeyboardBounds(
      props.displayWidth(),
      props.displayHeight(),
      floating(),
      floatPos(),
    );

  const palette = (): KeyboardPalette => resolveKeyboardPalette(props.tokens());

  // Smooth iOS / iPadOS slide-up entrance, slide-down exit, and synchronized
  // focused-window push-up avoidance via deskd's 120Hz WIN_SET_TRANSFORM.
  const ENTER_ANIM_MS = 240;
  const EXIT_ANIM_MS = 210;
  const mounted = signal(false);

  let lastBoundsKey = "";
  let lastBackdropKey = "";
  let lastInsetH = -1;
  let prevOpen = false;
  let pushedWinId = 0;
  let pushedShift = 0;
  let backdropRetryTimer: ReturnType<typeof setTimeout> | null = null;
  let exitHideTimer: ReturnType<typeof setTimeout> | null = null;

  const clearBackdropRetry = () => {
    if (backdropRetryTimer) {
      clearTimeout(backdropRetryTimer);
      backdropRetryTimer = null;
    }
  };

  const restorePushedWindow = (animMs = EXIT_ANIM_MS) => {
    if (pushedWinId <= 0) return;
    const wid = pushedWinId;
    pushedWinId = 0;
    pushedShift = 0;
    void host
      .call("ewok.window.setTransform", {
        winId: wid,
        reset: true,
        ease: animMs > 0 ? "out" : "none",
        durationMs: animMs,
      })
      .catch(() => {});
  };

  const syncPushAvoidance = (isOpen: boolean, animMs: number) => {
    const st = imeState();
    const b = bounds();
    if (!isOpen || !st.inputActive || st.focusedWinId <= 0 || b.mode === "ipados-floating") {
      restorePushedWindow(animMs);
      return;
    }
    const shift = computeKeyboardPushShift(
      st.cursorRect,
      b,
      props.topInset ? props.topInset() : 28,
    );
    if (pushedWinId > 0 && pushedWinId !== st.focusedWinId) {
      restorePushedWindow(EXIT_ANIM_MS);
    }
    if (shift > 0) {
      if (pushedWinId !== st.focusedWinId || Math.abs(pushedShift - shift) >= 2) {
        pushedWinId = st.focusedWinId;
        pushedShift = shift;
        void host
          .call("ewok.window.setTransform", {
            winId: st.focusedWinId,
            tx: 0,
            ty: -shift,
            scaleX: 1,
            scaleY: 1,
            opacity: 1,
            ease: "out",
            durationMs: animMs,
          })
          .catch(() => {});
      }
    } else if (pushedWinId > 0) {
      restorePushedWindow(animMs);
    }
  };

  const sendBackdrop = (
    style: "none" | "acrylic",
    tint: number,
    cornerRadius: number,
    attempt: number,
  ) => {
    if (!mounted()) return;
    void host
      .call("ewok.window.setBackdrop", {
        window: VIRTUAL_KEYBOARD_WIN_ID,
        style,
        radius: 22,
        tint,
        cornerRadius,
      })
      .catch(() => {
        if (!mounted() || attempt >= 3) return;
        clearBackdropRetry();
        backdropRetryTimer = setTimeout(() => {
          backdropRetryTimer = null;
          sendBackdrop(style, tint, cornerRadius, attempt + 1);
        }, 12);
      });
  };

  cleanup(() => {
    clearBackdropRetry();
    if (exitHideTimer) {
      clearTimeout(exitHideTimer);
      exitHideTimer = null;
    }
    restorePushedWindow(0);
  });

  // Effect 1: Open / close lifecycle.
  // First-frame bottom-edge slide-in is driven atomically by deskd on the very
  // first SURFACE_COMMIT (`pending_open_anim`), guaranteeing zero 1-frame flash
  // or teleport. Only mid-flight exit reversals and exit slide-downs use JS IPC.
  effect(() => {
    const isOpen = props.open();

    if (isOpen && !prevOpen) {
      prevOpen = true;
      if (exitHideTimer) {
        clearTimeout(exitHideTimer);
        exitHideTimer = null;
      }
      const b = bounds();
      const insetH = b.mode === "ipados-floating" ? 0 : b.height;
      if (insetH !== lastInsetH) {
        lastInsetH = insetH;
        void host
          .call("ewok.display.setInsets", {
            keyboardHeight: insetH,
            keyboardAnimMs: ENTER_ANIM_MS,
          })
          .catch(() => {});
      }

      if (!mounted()) {
        // Seed bounds key with the exact initial <Window> defaultPosition/defaultSize
        // so Effect 2 does not emit a redundant setBounds() during slide-in.
        lastBoundsKey = `${b.x},${b.y},${b.width},${b.height}`;
        lastBackdropKey = "";
        mounted.set(true);
      } else {
        // Seamlessly reverse an in-flight exit slide back to resting position.
        void host
          .call("ewok.window.setTransform", {
            window: VIRTUAL_KEYBOARD_WIN_ID,
            tx: 0,
            ty: 0,
            scaleX: 1,
            scaleY: 1,
            opacity: 1,
            ease: "out",
            durationMs: ENTER_ANIM_MS,
          })
          .catch(() => {});
      }
      return;
    }

    if (!isOpen && prevOpen) {
      prevOpen = false;
      stopBackspaceRepeat();
      pressedId.set(null);
      previewChar.set(null);
      clearBackdropRetry();
      if (lastInsetH !== 0) {
        lastInsetH = 0;
        void host
          .call("ewok.display.setInsets", {
            keyboardHeight: 0,
            keyboardAnimMs: EXIT_ANIM_MS,
          })
          .catch(() => {});
      }

      restorePushedWindow(EXIT_ANIM_MS);

      if (mounted()) {
        const b = bounds();
        const slideOutY = Math.max(b.height + 20, props.displayHeight() - b.y);
        void host
          .call("ewok.window.setTransform", {
            window: VIRTUAL_KEYBOARD_WIN_ID,
            tx: 0,
            ty: slideOutY,
            scaleX: 1,
            scaleY: 1,
            opacity: 0.72,
            ease: "out",
            durationMs: EXIT_ANIM_MS,
          })
          .catch(() => {});
        if (exitHideTimer) clearTimeout(exitHideTimer);
        exitHideTimer = setTimeout(() => {
          exitHideTimer = null;
          lastBoundsKey = "";
          lastBackdropKey = "";
          mounted.set(false);
        }, EXIT_ANIM_MS + 24);
      }
    }
  });

  // Effect 2: Live geometry, display insets, and acrylic backdrop sync while mounted.
  // Isolated from imeState() so typing / caret updates never trigger window bounds or backdrop IPC.
  effect(() => {
    if (!mounted()) return;
    const b = bounds();
    const tok = props.tokens();
    const key = `${b.x},${b.y},${b.width},${b.height}`;
    if (key !== lastBoundsKey) {
      lastBoundsKey = key;
      Window.get(VIRTUAL_KEYBOARD_WIN_ID)?.setBounds({
        origin: { x: b.x, y: b.y },
        size: { width: b.width, height: b.height },
      });
    }
    if (props.open()) {
      const insetH = b.mode === "ipados-floating" ? 0 : b.height;
      if (insetH !== lastInsetH) {
        lastInsetH = insetH;
        void host
          .call("ewok.display.setInsets", {
            keyboardHeight: insetH,
            keyboardAnimMs: 180,
          })
          .catch(() => {});
      }
    }
    const style = tok["--is-pixel"] ? "none" : "acrylic";
    const tint = tok["--is-light"] ? 0x24eef1f7 : 0x2e161922;
    const backdropKey = `${style}:${tint}:${b.cornerRadius}`;
    if (backdropKey !== lastBackdropKey) {
      lastBackdropKey = backdropKey;
      clearBackdropRetry();
      sendBackdrop(style, tint, b.cornerRadius, 0);
    }
  });

  // Effect 3: Focused app window push-up avoidance (iOS/iPadOS style).
  effect(() => {
    const isOpen = props.open();
    const st = imeState();
    const b = bounds();
    void st.inputActive;
    void st.focusedWinId;
    void st.cursorRect.y;
    void st.cursorRect.h;
    void b.y;
    void b.mode;
    if (isOpen) {
      syncPushAvoidance(true, ENTER_ANIM_MS);
    }
  });

  // Reset floating mode automatically if display narrows to iPhone portrait.
  effect(() => {
    if (props.displayWidth() < 640 && floating()) {
      floating.set(false);
    }
  });

  const extraModsMask = () =>
    (ctrlArmed() ? MOD.CTRL : 0) | (altArmed() ? MOD.ALT : 0);

  const consumeTransientMods = () => {
    if (shiftState() === "once") shiftState.set("off");
    if (ctrlArmed()) ctrlArmed.set(false);
    if (altArmed()) altArmed.set(false);
  };

  const imeEnabled = () =>
    imeState().active.kind !== "passthrough" && extraModsMask() === 0;

  const fireBackspaceOnce = () => {
    if (imeEnabled()) {
      sendImeKey(HID.BACKSPACE, 0, 0);
      return;
    }
    sendHidKey(HID.BACKSPACE, extraModsMask(), 0);
    const cur = wordPrefix();
    if (cur.length > 0) wordPrefix.set(cur.slice(0, -1));
  };

  const commitSuggestion = (word: string) => {
    const cur = wordPrefix();
    let tail = word;
    if (cur && word.toLowerCase().startsWith(cur.toLowerCase())) {
      tail = word.slice(cur.length);
    } else if (cur) {
      for (let i = 0; i < cur.length; i++) sendHidKey(HID.BACKSPACE, 0, 0);
    }
    sendTextCommit(`${tail} `);
    wordPrefix.set("");
    if (shiftState() === "once") shiftState.set("off");
  };

  const resolveCharForKey = (k: KeyDef, useAlt: boolean): string => {
    const base = k.label ?? "";
    if (useAlt && k.alt) return k.alt;
    const isLetter = base.length === 1 && base >= "a" && base <= "z";
    if (isLetter) return shiftState() !== "off" ? base.toUpperCase() : base;
    if (bounds().mode === "ipados-wide" && shiftState() === "once" && k.alt) {
      return k.alt;
    }
    return base;
  };

  const triggerKey = (k: KeyDef, flicked = false) => {
    const mods = extraModsMask();
    const useIme = imeEnabled();
    switch (k.kind) {
      case "char": {
        const ch = resolveCharForKey(k, flicked);
        if (useIme) {
          const lower = ch.toLowerCase();
          const mapped = CHAR_TO_HID[ch] ?? CHAR_TO_HID[lower];
          const isUpper = ch >= "A" && ch <= "Z";
          const codeByte = ch.length === 1 && ch.charCodeAt(0) < 0x7f ? ch.charCodeAt(0) : 0;
          const keyMods = isUpper || mapped?.shifted ? MOD.SHIFT : 0;
          if (mapped) {
            sendImeKey(mapped.code, keyMods, codeByte, ch);
          } else {
            sendTextCommit(ch);
          }
          wordPrefix.set("");
        } else {
          sendCharacter(ch, mods);
          if (mods === 0 && /^[A-Za-z]$/.test(ch)) {
            wordPrefix.set((wordPrefix() + ch).slice(-24));
          } else {
            wordPrefix.set("");
          }
        }
        consumeTransientMods();
        break;
      }
      case "shift": {
        const now = Date.now();
        const cur = shiftState();
        if (cur === "caps") {
          shiftState.set("off");
        } else if (cur === "once" && now - lastShiftTapAt <= 360) {
          shiftState.set("caps");
        } else if (cur === "once") {
          shiftState.set("off");
        } else {
          shiftState.set("once");
        }
        lastShiftTapAt = now;
        break;
      }
      case "caps": {
        shiftState.set(shiftState() === "caps" ? "off" : "caps");
        break;
      }
      case "backspace": {
        fireBackspaceOnce();
        break;
      }
      case "return": {
        if (useIme) sendImeKey(HID.ENTER, 0, 0);
        else sendHidKey(HID.ENTER, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "tab": {
        sendHidKey(HID.TAB, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "esc": {
        if (useIme) sendImeKey(HID.ESC, 0, 0);
        else sendHidKey(HID.ESC, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "space": {
        if (useIme) sendImeKey(HID.SPACE, 0, 0x20);
        else sendHidKey(HID.SPACE, mods, mods === 0 ? 0x20 : 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "ctrl": {
        ctrlArmed.set(!ctrlArmed());
        break;
      }
      case "alt": {
        altArmed.set(!altArmed());
        break;
      }
      case "left": {
        if (useIme && imeState().preedit.length > 0) sendImeKey(HID.LEFT, 0, 0);
        else sendHidKey(HID.LEFT, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "right": {
        if (useIme && imeState().preedit.length > 0) sendImeKey(HID.RIGHT, 0, 0);
        else sendHidKey(HID.RIGHT, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "up": {
        if (useIme && imeState().preedit.length > 0) sendImeKey(HID.UP, 0, 0);
        else sendHidKey(HID.UP, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "down": {
        if (useIme && imeState().preedit.length > 0) sendImeKey(HID.DOWN, 0, 0);
        else sendHidKey(HID.DOWN, mods, 0);
        wordPrefix.set("");
        consumeTransientMods();
        break;
      }
      case "page-numbers": {
        page.set("numbers");
        break;
      }
      case "page-symbols": {
        page.set(page() === "symbols" ? "alpha" : "symbols");
        break;
      }
      case "page-alpha": {
        page.set("alpha");
        break;
      }
      case "emoji": {
        page.set(page() === "emoji" ? "alpha" : "emoji");
        break;
      }
      case "dismiss": {
        props.onClose();
        break;
      }
    }
  };

  const handleKeyDown = (k: KeyDef, y: number | null) => {
    pressedId.set(k.id);
    flickTriggered = false;
    flickStartY = y;
    if (k.kind === "char") {
      previewChar.set(resolveCharForKey(k, false));
    }
    if (k.kind === "backspace") {
      stopBackspaceRepeat();
      fireBackspaceOnce();
      bsDelayTimer = setTimeout(() => {
        bsRepeatTimer = setInterval(() => {
          fireBackspaceOnce();
        }, 75);
      }, 420);
    }
  };

  const handleKeyMove = (k: KeyDef, y: number | null) => {
    if (
      pressedId() === k.id &&
      k.kind === "char" &&
      k.alt &&
      bounds().mode === "ipados-regular" &&
      flickStartY !== null &&
      y !== null &&
      y - flickStartY >= 12
    ) {
      flickTriggered = true;
      previewChar.set(k.alt);
    }
  };

  const handleKeyUp = (k: KeyDef) => {
    const wasPressed = pressedId() === k.id;
    pressedId.set(null);
    previewChar.set(null);
    flickStartY = null;
    if (k.kind === "backspace") {
      stopBackspaceRepeat();
      return;
    }
    if (wasPressed) {
      triggerKey(k, flickTriggered);
    }
    flickTriggered = false;
  };

  const handleKeyCancel = (k: KeyDef) => {
    if (pressedId() === k.id) {
      pressedId.set(null);
      previewChar.set(null);
      flickStartY = null;
      flickTriggered = false;
      if (k.kind === "backspace") stopBackspaceRepeat();
    }
  };

  return (
    <If when={mounted()}>
      <Window
        id={VIRTUAL_KEYBOARD_WIN_ID}
        kind="overlay"
        level="screenSaver"
        frame="none"
        pointerEvents="auto"
        defaultPosition={{ x: bounds().x, y: bounds().y }}
        defaultSize={{ width: bounds().width, height: bounds().height }}
        transparent
        focusable={false}
        movable={false}
        resizable={false}
        minimizable={false}
        maximizable={false}
        closable={false}
        taskbar={false}
        shadow={false}
      >
        <View
          accessible={true}
          accessibilityLabel={`Virtual Keyboard (${bounds().mode})`}
          style={{
            width: bounds().width,
            height: bounds().height,
            borderRadius: bounds().cornerRadius,
            backgroundColor: palette().shellBg,
            borderWidth: bounds().cornerRadius > 0 ? 1 : 0,
            borderTopWidth: 1,
            borderColor: palette().shellBorder,
            overflow: "hidden",
            flexDirection: "column",
          }}
        >
          <KeyboardTopBar
            mode={() => bounds().mode}
            canFloat={() => props.displayWidth() >= 640}
            floating={floating}
            palette={palette}
            previewChar={previewChar}
            wordPrefix={wordPrefix}
            onSuggestion={commitSuggestion}
            onToggleFloat={() => floating.set(!floating())}
            onClose={props.onClose}
          />

          {/* Main Key Grid or Emoji Picker: ONLY rebuilds when mode/page/dimensions change */}
          {() => {
            const b = bounds();
            const m = b.mode;
            const p = page();
            const isIos = m === "ios-compact";
            const isFloating = m === "ipados-floating";
            const isWide = m === "ipados-wide";

            if (p === "emoji") {
              const compact = isIos || isFloating;
              return (
                <View
                  style={{
                    flex: 1,
                    paddingHorizontal: compact ? 6 : 12,
                    paddingVertical: 8,
                    justifyContent: "space-between",
                    gap: 6,
                  }}
                >
                  {EMOJI_ROWS.map((row) => (
                    <View style={{ flexDirection: "row", gap: 6, flex: 1 }}>
                      {row.map((em) => (
                        <View
                          accessible={true}
                          role="button"
                          accessibilityLabel={`Emoji ${em}`}
                          style={{
                            flex: 1,
                            borderRadius: 8,
                            backgroundColor: palette().keyBg,
                            alignItems: "center",
                            justifyContent: "center",
                          }}
                          onPress={() => sendTextCommit(em)}
                        >
                          <Text style={{ fontSize: compact ? 18 : 20 }}>{em}</Text>
                        </View>
                      ))}
                    </View>
                  ))}
                  <View style={{ flexDirection: "row", gap: 6, height: compact ? 38 : 40 }}>
                    <View
                      accessible={true}
                      role="button"
                      accessibilityLabel="Back to ABC"
                      style={{
                        flex: 1.5,
                        borderRadius: 7,
                        backgroundColor: palette().modBg,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                      onPress={() => page.set("alpha")}
                    >
                      <Text style={{ fontSize: 13, fontWeight: "600", color: palette().fg }}>
                        ABC
                      </Text>
                    </View>
                    <View
                      accessible={true}
                      role="button"
                      accessibilityLabel="Key Space"
                      style={{
                        flex: 4.5,
                        borderRadius: 7,
                        backgroundColor: palette().keyBg,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                      onPress={() => sendHidKey(HID.SPACE, 0, 0x20)}
                    >
                      <Text style={{ fontSize: 13, fontWeight: "500", color: palette().fg }}>
                        space
                      </Text>
                    </View>
                    <View
                      accessible={true}
                      role="button"
                      accessibilityLabel="Key Backspace"
                      style={{
                        flex: 1.4,
                        borderRadius: 7,
                        backgroundColor: palette().modBg,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                      onPress={fireBackspaceOnce}
                    >
                      <Image src={iconBackspace(palette().fg)} style={{ width: 18, height: 18 }} />
                    </View>
                  </View>
                </View>
              );
            }

            const rows = rowsFor(m, p);
            const rowCount = rows.length;
            const bigPhone = isIos && b.width >= 500;
            const padX = isIos ? (bigPhone ? 8 : 4) : isFloating ? 6 : 10;
            const padY = isIos ? (bigPhone ? 10 : 6) : 8;
            const rowGap = isIos ? (bigPhone ? 11 : 7) : isWide ? 6 : 7;
            const keyGap = isIos ? (bigPhone ? 7 : 5) : isFloating ? 4 : 6;
            const radius = isIos ? (bigPhone ? 7 : 5) : isFloating ? 6 : 7;
            const topH = isIos || isFloating ? 34 : 36;
            const chinH = isIos ? (bigPhone ? 42 : 30) : isFloating ? 22 : 0;
            const gridAvailH = Math.max(140, b.height - topH - chinH - padY * 2);
            const keyH = Math.max(32, Math.floor((gridAvailH - rowGap * (rowCount - 1)) / rowCount));

            return (
              <View
                style={{
                  flex: 1,
                  paddingHorizontal: padX,
                  paddingVertical: padY,
                  gap: rowGap,
                  justifyContent: "center",
                }}
              >
                {rows.map((row, rowIdx) => {
                  const indentX =
                    (isIos || isFloating) && p === "alpha" && rowIdx === 1
                      ? Math.max(10, Math.round(b.width * 0.045))
                      : 0;
                  return (
                    <View
                      style={{
                        flexDirection: "row",
                        gap: keyGap,
                        paddingHorizontal: indentX,
                        height: keyH,
                        alignItems: "center",
                      }}
                    >
                      {row.map((k) => (
                        <KeyButton
                          keyDef={k}
                          mode={m}
                          keyHeight={keyH}
                          radius={radius}
                          palette={palette}
                          shiftState={shiftState}
                          ctrlArmed={ctrlArmed}
                          altArmed={altArmed}
                          page={page}
                          pressedId={pressedId}
                          onKeyDown={handleKeyDown}
                          onKeyMove={handleKeyMove}
                          onKeyUp={handleKeyUp}
                          onKeyCancel={handleKeyCancel}
                        />
                      ))}
                    </View>
                  );
                })}
              </View>
            );
          }}

          {/* Bottom Chin: iOS Globe + Home Bar + Dismiss OR iPadOS Floating Drag Handle */}
          {() => {
            const b = bounds();
            const m = b.mode;
            const pal = palette();
            if (m === "ios-compact") {
              const bigPhone = b.width >= 500;
              return (
                <View
                  style={{
                    height: bigPhone ? 42 : 30,
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                    paddingHorizontal: bigPhone ? 24 : 18,
                    paddingBottom: bigPhone ? 6 : 4,
                  }}
                >
                  <View
                    accessible={true}
                    role="button"
                    accessibilityLabel="Switch Emoji"
                    style={{
                      width: bigPhone ? 38 : 32,
                      height: bigPhone ? 30 : 24,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                    onPress={() => page.set(page() === "emoji" ? "alpha" : "emoji")}
                  >
                    <Image
                      src={iconGlobe(pal.fgAlt)}
                      style={{ width: bigPhone ? 22 : 18, height: bigPhone ? 22 : 18 }}
                    />
                  </View>
                  <View
                    style={{
                      width: bigPhone ? 134 : 96,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: pal.grabber,
                    }}
                  />
                  <View
                    accessible={true}
                    role="button"
                    accessibilityLabel="Dismiss Keyboard"
                    style={{
                      width: bigPhone ? 38 : 32,
                      height: bigPhone ? 30 : 24,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                    onPress={props.onClose}
                  >
                    <Image
                      src={iconDismissKeyboard(pal.fgAlt)}
                      style={{ width: bigPhone ? 23 : 19, height: bigPhone ? 23 : 19 }}
                    />
                  </View>
                </View>
              );
            }
            if (m === "ipados-floating") {
              return (
                <View
                  accessible={true}
                  role="button"
                  accessibilityLabel="Drag Floating Keyboard"
                  style={{
                    height: 22,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                  onPressDown={() => {
                    void host
                      .call("ewok.window.startMove", { window: VIRTUAL_KEYBOARD_WIN_ID })
                      .catch(() => {});
                  }}
                >
                  <View
                    style={{
                      width: 68,
                      height: 4,
                      borderRadius: 2,
                      backgroundColor: pal.grabber,
                    }}
                  />
                </View>
              );
            }
            return null;
          }}
        </View>
      </Window>
    </If>
  );
}
