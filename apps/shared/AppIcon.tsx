// Unified EwokOS App Icon Tile component.
//
// Renders either:
//  - Standard EwokOS vector app icon (128x128 Apple G2 squircle), OR
//  - Native EwokOS X application icon: standard Apple G2 squircle studio
//    backdrop layered with the app's native PNG icon centered inside the
//    squircle safe zone (`file:///apps/<name>/res/icon.png`).

import { Image, View } from "nsh";
import { appIcon, standardIconBackdrop } from "./icons";

export interface AppIconTileProps {
  icon: string;
  name: string;
  iconFile?: string;
  accent?: string;
  size: number;
  borderRadius?: number;
}

export function AppIconTile(props: AppIconTileProps) {
  const s = () => props.size;
  const r = () => props.borderRadius ?? Math.round(props.size * 0.24);
  // Inner safe zone inside the 112/128 Apple squircle leaves balanced studio
  // margins on all four sides so rectangular and round X icons never clip.
  const inner = () => Math.max(12, Math.round(props.size * 0.6));

  return (
    <View
      style={{
        width: s(),
        height: s(),
        position: "relative",
        alignItems: "center",
        justifyContent: "center",
      }}
    >
      <If when={Boolean(props.iconFile)}>
        <Image
          src={standardIconBackdrop(props.accent)}
          style={{
            position: "absolute",
            top: 0,
            left: 0,
            width: s(),
            height: s(),
          }}
        />
        <Image
          src={props.iconFile ?? ""}
          resizeMode="contain"
          style={{
            width: inner(),
            height: inner(),
          }}
        />
      </If>
      <If when={!props.iconFile}>
        <Image
          src={appIcon(props.icon, props.name)}
          style={{
            width: s(),
            height: s(),
            borderRadius: r(),
          }}
        />
      </If>
    </View>
  );
}
