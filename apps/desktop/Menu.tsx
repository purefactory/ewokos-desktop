// A pull-down menu: a popup window of its own under its menu bar title.
// deskd grabs the pointer for it; a press anywhere else dismisses it.

import { cleanup, effect, Image, signal, Text, View } from "nsh";
import { Window } from "nsh/desktop";
import { GLYPHS, GLYPHS_DARK, GLYPHS_GREEN } from "./icons";
import { prefs, setWindowBackdrop } from "./system";
import { type MenuPalette, resolveMenuTheme, theme } from "./theme";

export type MenuItem =
  | { type: "separator" }
  | { label: string; shortcut?: string; checked?: boolean; disabled?: boolean; onSelect?: () => void };

export interface MenuSpec {
  /** Unique among the bar's menus: its window id is `menu-<id>`. */
  id: string;
  /** The title in the bar (`null`: the bar draws it, the EwokOS emblem). */
  label: string | null;
  bold?: boolean;
  items: () => MenuItem[];
}

const m = theme.menu;

/** The menu's content size, for its window (it does not follow layout). */
export function menuSize(items: MenuItem[]): { width: number; height: number } {
  let height = m.padding * 2;
  let chars = 0;
  for (const item of items) {
    if ("type" in item) height += m.separatorHeight;
    else {
      height += m.itemHeight;
      chars = Math.max(chars, item.label.length + (item.shortcut ? item.shortcut.length + 4 : 0));
    }
  }
  const width = Math.max(m.minWidth, Math.ceil(chars * m.charWidth) + m.itemPadX * 2 + m.checkWidth + 16);
  return { width, height };
}

/** Open while it is mounted: the bar mounts it when its title is pressed,
 * at the title's place then. */
export function MenuWindow(props: {
  spec: MenuSpec;
  at: { x: number; y: number };
  onClose: (byDismiss?: boolean) => void;
}) {
  const winId = `menu-${props.spec.id}`;
  const items = () => props.spec.items();
  const mt = (): MenuPalette => resolveMenuTheme(prefs());

  const syncBackdrop = () => {
    const p = mt();
    void setWindowBackdrop(winId, {
      style: p.backdropStyle,
      radius: p.backdropRadius,
      tint: p.backdropTint,
      cornerRadius: m.radius,
    });
  };
  effect(() => {
    syncBackdrop();
  });
  const initTimer = setTimeout(syncBackdrop, 20);
  cleanup(() => clearTimeout(initTimer));

  const select = (item: MenuItem) => {
    if ("type" in item || item.disabled) return;
    props.onClose(false);
    item.onSelect?.();
  };
  return (
    <Window
      id={winId}
      kind="popup"
      onOpenChange={({ open }: { open: boolean }) => {
        if (!open) props.onClose(true);
      }}
      defaultPosition={props.at}
      defaultSize={menuSize(items())}
      transparent
      focusable={false}
      taskbar={false}
    >
      <View
        style={{
          flex: 1,
          padding: m.padding,
          borderRadius: m.radius,
          borderWidth: 1,
          borderColor: mt().border,
          backgroundColor: mt().bg,
        }}
      >
        <Each of={items()}>
          {(item) =>
            "type" in item() ? (
              <View style={{ height: m.separatorHeight, justifyContent: "center", paddingHorizontal: m.itemPadX }}>
                <View style={{ height: 1, backgroundColor: mt().separator }} />
              </View>
            ) : (
              <MenuRow
                item={item() as Exclude<MenuItem, { type: "separator" }>}
                palette={mt}
                onPress={() => select(item())}
              />
            )
          }
        </Each>
      </View>
    </Window>
  );
}

function MenuRow(props: {
  item: Exclude<MenuItem, { type: "separator" }>;
  palette: () => MenuPalette;
  onPress: () => void;
}) {
  const item = () => props.item;
  const hovered = signal(false);
  const active = () => hovered() && !item().disabled;
  const checkGlyph = () =>
    props.palette().isPixel
      ? active()
        ? GLYPHS_DARK.check
        : GLYPHS_GREEN.check
      : props.palette().isLight && !active()
        ? GLYPHS_DARK.check
        : GLYPHS.check;
  return (
    <View
      onPress={props.onPress}
      onMouseEnter={() => hovered.set(true)}
      onMouseLeave={() => hovered.set(false)}
      role="menuitem"
      accessibilityLabel={item().label}
      style={{
        height: m.itemHeight,
        flexDirection: "row",
        alignItems: "center",
        paddingHorizontal: m.itemPadX,
        borderRadius: m.itemRadius,
        backgroundColor: active() ? props.palette().hoverBg : "transparent",
      }}
    >
      <View style={{ width: m.checkWidth, alignItems: "center", justifyContent: "center" }}>
        {item().checked ? <Image src={checkGlyph()} style={{ width: 16, height: 16 }} /> : null}
      </View>
      <Text
        style={{
          flex: 1,
          fontSize: m.fontSize,
          color: item().disabled
            ? props.palette().disabled
            : active()
              ? props.palette().hoverText
              : props.palette().text,
        }}
      >
        {item().label}
      </Text>
      {item().shortcut ? (
        <Text
          style={{
            fontSize: m.fontSize,
            color: item().disabled
              ? props.palette().disabled
              : active()
                ? props.palette().hoverShortcut
                : props.palette().shortcut,
          }}
        >
          {item().shortcut}
        </Text>
      ) : null}
    </View>
  );
}
