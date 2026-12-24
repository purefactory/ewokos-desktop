import { Text, View } from "nsh";
import { Button } from "nsh/base";
import {
  type DisplayInfo,
  type FontsConfig,
  type GpuInfo,
  type Palette,
  RESOLUTION_PRESETS,
} from "./data";

export function DisplayPane(props: {
  ui: Palette;
  display: DisplayInfo;
  gpu: GpuInfo;
  fonts: FontsConfig;
  switchingRes: string | null;
  onSelectResolution: (width: number, height: number) => void;
  onSelectFont: (name: string) => void;
}) {
  const { ui, display: d, gpu: g, fonts: fc } = props;
  const curW = d.physicalWidth ?? d.width ?? 2752;
  const curH = d.physicalHeight ?? d.height ?? 2064;
  const logicalW = d.width ?? curW;
  const logicalH = d.height ?? curH;
  const curScale = d.scale ?? 1;
  const families =
    fc.families && fc.families.length > 0
      ? fc.families
      : [
          { name: "sarasa-mono-sc", label: "Sarasa Mono SC", file: "/usr/system/fonts/SarasaMonoSC-Regular.ttf" },
          { name: "system-cn", label: "EwokOS System CN", file: "/usr/system/fonts/system-cn.ttf" },
          { name: "Hack-Regular", label: "Hack", file: "/usr/system/fonts/Hack-Regular.ttf" },
        ];
  const activeFont = fc.default ?? "sarasa-mono-sc";

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View style={{ flexDirection: "column", gap: 8 }}>
        <View
          style={{
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
            paddingHorizontal: 4,
          }}
        >
          <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary }}>
            RESOLUTION (LIVE SWITCH · /etc/display.json)
          </Text>
          <Text style={{ fontSize: 13, color: ui.muted }}>
            {curScale !== 1
              ? `${curW} × ${curH} · ${logicalW} × ${logicalH} pt @${curScale}x`
              : `${curW} × ${curH}`}
          </Text>
        </View>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: ui.isFluent ? ui.cardRadius : 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          {RESOLUTION_PRESETS.map((preset, idx) => {
            const active = curW === preset.width && curH === preset.height;
            const busy = props.switchingRes === preset.id;
            return (
              <Button
                key={preset.id}
                onPress={() => props.onSelectResolution(preset.width, preset.height)}
                hoverStyle={{ backgroundColor: ui.rowHover }}
                style={{
                  minHeight: 40,
                  paddingHorizontal: 14,
                  paddingVertical: 6,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                  backgroundColor: active ? ui.rowHover : "transparent",
                  borderBottomWidth: idx < RESOLUTION_PRESETS.length - 1 ? 1 : 0,
                  borderColor: ui.hairline,
                }}
              >
                <View style={{ flexDirection: "column", gap: 1 }}>
                  <View style={{ flexDirection: "row", alignItems: "center", gap: 7 }}>
                    <Text style={{ fontSize: 13, fontWeight: "600", color: ui.text }}>
                      {`${preset.width} × ${preset.height}`}
                    </Text>
                    <View
                      style={{
                        paddingHorizontal: 5,
                        paddingVertical: 1,
                        borderRadius: 4,
                        backgroundColor: ui.surface,
                      }}
                    >
                      <Text style={{ fontSize: 10, fontWeight: "600", color: ui.secondary }}>
                        {preset.aspect}
                      </Text>
                    </View>
                    <Text style={{ fontSize: 12, fontWeight: "500", color: ui.secondary }}>
                      {preset.label}
                    </Text>
                  </View>
                  <Text style={{ fontSize: 11, color: ui.muted }}>{preset.detail}</Text>
                </View>

                <View style={{ flexDirection: "row", alignItems: "center", gap: 7 }}>
                  {busy ? (
                    <Text style={{ fontSize: 11, fontWeight: "600", color: ui.secondary }}>
                      Switching…
                    </Text>
                  ) : active ? (
                    <Text style={{ fontSize: 11, fontWeight: "600", color: ui.accent }}>
                      Active
                    </Text>
                  ) : null}
                  <View
                    style={{
                      width: 18,
                      height: 18,
                      borderRadius: 9,
                      borderWidth: 2,
                      borderColor: active ? ui.accent : ui.muted,
                      backgroundColor: active ? ui.accent : "transparent",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    {active ? (
                      <View
                        style={{
                          width: 6,
                          height: 6,
                          borderRadius: 3,
                          backgroundColor: ui.onAccent,
                        }}
                      />
                    ) : null}
                  </View>
                </View>
              </Button>
            );
          })}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          DISPLAY & ACCELERATION
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: ui.isFluent ? ui.cardRadius : 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          <View
            style={{
              minHeight: 48,
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              borderBottomWidth: 1,
              borderColor: ui.hairline,
            }}
          >
            <View style={{ gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Resolution</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Active framebuffer geometry</Text>
            </View>
            <Text style={{ fontSize: 15, fontWeight: "600", color: ui.text }}>
              {`${curW} × ${curH}`}
            </Text>
          </View>

          <View
            style={{
              minHeight: 48,
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              borderBottomWidth: 1,
              borderColor: ui.hairline,
            }}
          >
            <View style={{ gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Safe Area</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>{`Shape: ${d.shape ?? "rect"}`}</Text>
            </View>
            <Text style={{ fontSize: 14, color: ui.secondary }}>
              {d.safe ? `${d.safe.width} × ${d.safe.height} @ ${d.safe.x},${d.safe.y}` : "Full Panel"}
            </Text>
          </View>

          <View
            style={{
              minHeight: 48,
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            <View style={{ gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Graphics Engine</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Desk Protocol v1.2 Subsurface & Backdrop</Text>
            </View>
            <Text
              style={{
                fontSize: 14,
                fontWeight: "600",
                color: g.g2dAvailable || g.g2dAccel ? "#30d158" : ui.secondary,
              }}
            >
              {g.g2dAvailable || g.g2dAccel ? "G2D Hardware Active" : "Software Blit"}
            </Text>
          </View>
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          SYSTEM TYPOGRAPHY (/etc/desk/fonts.json)
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: ui.isFluent ? ui.cardRadius : 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          {families.map((fam, idx) => {
            const sel = fam.name === activeFont;
            return (
              <Button
                key={fam.name}
                onPress={() => props.onSelectFont(fam.name)}
                hoverStyle={{ backgroundColor: ui.rowHover }}
                style={{
                  minHeight: 48,
                  paddingHorizontal: 16,
                  paddingVertical: 9,
                  flexDirection: "row",
                  alignItems: "center",
                  justifyContent: "space-between",
                  borderBottomWidth: idx < families.length - 1 ? 1 : 0,
                  borderColor: ui.hairline,
                  backgroundColor: "transparent",
                }}
              >
                <View style={{ flexDirection: "column", gap: 2 }}>
                  <Text style={{ fontSize: 15, fontWeight: sel ? "600" : "400", color: ui.text }}>
                    {fam.label ?? fam.name}
                  </Text>
                  <Text style={{ fontSize: 13, color: ui.muted }}>{fam.file}</Text>
                </View>
                <View
                  style={{
                    width: 18,
                    height: 18,
                    borderRadius: 9,
                    borderWidth: 2,
                    borderColor: sel ? ui.accent : ui.muted,
                    backgroundColor: sel ? ui.accent : "transparent",
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  {sel ? <View style={{ width: 6, height: 6, borderRadius: 3, backgroundColor: ui.onAccent }} /> : null}
                </View>
              </Button>
            );
          })}
        </View>
      </View>
    </View>
  );
}

export function GeneralPane(props: {
  ui: Palette;
  onLaunch: (path: string, args: string[]) => void;
}) {
  const { ui, onLaunch } = props;
  const quickApps = [
    { label: "Finder", path: "/bin/nsh", args: ["--app-id", "finder", "/apps/finder"] },
    { label: "Music", path: "/bin/nsh", args: ["--app-id", "music", "/apps/music"] },
    { label: "Video", path: "/bin/nsh", args: ["--app-id", "video", "/apps/video"] },
    { label: "Studio 3D", path: "/bin/nsh", args: ["--app-id", "studio3d", "/apps/studio3d"] },
    { label: "Prism", path: "/bin/nsh", args: ["--app-id", "prism", "/apps/prism"] },
    { label: "Task Manager", path: "/bin/taskmgr", args: [] },
  ];

  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View
        style={{
          backgroundColor: ui.card,
          borderRadius: 11,
          borderWidth: 1,
          borderColor: ui.hairline,
          padding: 18,
          flexDirection: "row",
          alignItems: "center",
          gap: 16,
        }}
      >
        <View
          style={{
            width: 52,
            height: 52,
            borderRadius: 14,
            backgroundColor: ui.accent,
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <Text style={{ fontSize: 22, fontWeight: "700", color: ui.onAccent }}>E</Text>
        </View>
        <View style={{ flex: 1, gap: 3 }}>
          <Text style={{ fontSize: 19, fontWeight: "700", color: ui.text }}>EwokOS Desktop</Text>
          <Text style={{ fontSize: 14, color: ui.secondary }}>
            AArch64 Micro-Kernel · Pure Native /bin/nsh Runtime
          </Text>
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          SYSTEM SERVICES
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: ui.isFluent ? ui.cardRadius : 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          {[
            ["Compositor", "/drivers/deskd", "Desk Protocol v1.2"],
            ["Audio Mixer", "/drivers/audiod · /dev/audio", "48 kHz Stereo · 16 Streams"],
            ["Config Root", "/etc/desk/", "theme.json · settings.json"],
          ].map(([title, sub, val], idx) => (
            <View
              key={title}
              style={{
                minHeight: 48,
                paddingHorizontal: 16,
                paddingVertical: 10,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
                borderBottomWidth: idx < 2 ? 1 : 0,
                borderColor: ui.hairline,
              }}
            >
              <View style={{ gap: 2 }}>
                <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>{title}</Text>
                <Text style={{ fontSize: 13, color: ui.secondary }}>{sub}</Text>
              </View>
              <Text style={{ fontSize: 14, color: ui.secondary }}>{val}</Text>
            </View>
          ))}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          QUICK LAUNCH
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: ui.isFluent ? ui.cardRadius : 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            padding: 12,
            flexDirection: "row",
            flexWrap: "wrap",
            gap: 8,
          }}
        >
          {quickApps.map((app) => (
            <Button
              key={app.label}
              onPress={() => onLaunch(app.path, app.args)}
              hoverStyle={{ backgroundColor: ui.controlHover }}
              style={{
                height: 38,
                paddingHorizontal: 13,
                borderRadius: 7,
                backgroundColor: ui.control,
                alignItems: "center",
                justifyContent: "center",
              }}
            >
              <Text style={{ fontSize: 14, fontWeight: "500", color: ui.text }}>{app.label}</Text>
            </Button>
          ))}
        </View>
      </View>
    </View>
  );
}
