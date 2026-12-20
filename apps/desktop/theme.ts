// The shell's look (macOS dark): every size and color in one place.

export const theme = {
  font: {
    /** Average advance of the UI font (Sarasa Mono SC: half its size), for
     * sizing windows that do not follow their content. */
    charWidth: 0.55,
  },
  menuBar: {
    height: 40,
    padX: 16,
    gap: 4,
    fontSize: 16,
    background: "#14161ACC",
    border: "#FFFFFF1A",
    text: "#FFFFFF",
    titlePadX: 12,
    titleRadius: 7,
    titleOpen: "#FFFFFF33",
    glyph: 20,
  },
  menu: {
    minWidth: 260,
    padding: 6,
    radius: 10,
    background: "#252528F5",
    border: "#FFFFFF2E",
    separator: "#FFFFFF24",
    separatorHeight: 12,
    itemHeight: 36,
    itemPadX: 12,
    itemRadius: 6,
    checkWidth: 26,
    fontSize: 16,
    charWidth: 20 * 0.55,
    text: "#FFFFFF",
    shortcut: "#FFFFFF8C",
    disabled: "#FFFFFF52",
  },
  dock: {
    icon: 60,
    gap: 10,
    padX: 10,
    padY: 8,
    /** The running dot's row under the icons. */
    dotRow: 8,
    dot: 5,
    radius: 22,
    marginBottom: 24,
    /** Transparent room above the pill, for the hover tooltip label. */
    headroom: 38,
    background: "#2A2A2EB8",
    border: "#FFFFFF33",
    separator: "#FFFFFF40",
    dotColor: "#FFFFFFD9",
  },
  desktop: {
    title: 64,
    subtitle: 20,
    text: "#FFFFFF",
    subtle: "#FFFFFFB3",
  },
} as const;
