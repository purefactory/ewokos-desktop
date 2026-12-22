import { Image, signal, Text, View } from "nsh";
import { Button, Input } from "nsh/base";
import {
  ACCENTS,
  AR_TINTS,
  DEFAULT_AR_TINT,
  GLASS_TINTS,
  normalizeHexColor,
  type Palette,
  PHOTO_WALLPAPERS,
  STUDIO_WALLPAPERS,
  type SystemPrefs,
  THEMES,
  TITLE_PRESETS,
  wallpaperById,
  type WallpaperPreset,
} from "./data";

interface PaneProps {
  ui: Palette;
  p: SystemPrefs;
  compact?: boolean;
  onApply: (patch: Partial<SystemPrefs>, label: string) => void;
  onReset: () => void;
}

function Toggle(props: { ui: Palette; on: boolean; onToggle: () => void }) {
  return (
    <Button
      onPress={props.onToggle}
      style={{
        width: 42,
        height: 24,
        borderRadius: 12,
        padding: 2,
        backgroundColor: props.on ? props.ui.accent : props.ui.control,
        flexDirection: "row",
        alignItems: "center",
        justifyContent: props.on ? "flex-end" : "flex-start",
      }}
    >
      <View
        style={{
          width: 20,
          height: 20,
          borderRadius: 10,
          backgroundColor: props.ui.isPixel ? (props.on ? "#020A04" : "#39FF6A") : "#ffffff",
        }}
      />
    </Button>
  );
}

function Segmented<T extends string>(props: {
  ui: Palette;
  options: Array<{ id: T; label: string }>;
  active: T;
  onPick: (id: T) => void;
}) {
  return (
    <View
      style={{
        flexDirection: "row",
        backgroundColor: props.ui.surface,
        borderRadius: 8,
        padding: 2,
        gap: 2,
      }}
    >
      {props.options.map((opt) => {
        const sel = opt.id === props.active;
        return (
          <Button
            key={opt.id}
            onPress={() => props.onPick(opt.id)}
            hoverStyle={{ backgroundColor: sel ? props.ui.card : props.ui.rowHover }}
            style={{
              height: 34,
              paddingHorizontal: 14,
              borderRadius: 7,
              backgroundColor: sel ? props.ui.card : "transparent",
              alignItems: "center",
              justifyContent: "center",
            }}
          >
            <Text
              style={{
                fontSize: 14,
                fontWeight: sel ? "600" : "400",
                color: sel ? props.ui.text : props.ui.secondary,
              }}
            >
              {opt.label}
            </Text>
          </Button>
        );
      })}
    </View>
  );
}

const customArHex = signal<string>(DEFAULT_AR_TINT);
const customArErr = signal<string>("");
let lastSyncedArTint = "";

export function AppearancePane({ ui, p, compact, onApply }: PaneProps) {
  const activeArTint = (p.arTint ?? DEFAULT_AR_TINT).toUpperCase();
  if (activeArTint !== lastSyncedArTint) {
    lastSyncedArTint = activeArTint;
    customArHex.set(activeArTint);
  }
  const activeArSpec = AR_TINTS.find((c) => c.id.toUpperCase() === activeArTint);
  const submitCustomArHex = (raw: string) => {
    const norm = normalizeHexColor(raw);
    if (!norm) {
      customArErr.set("Use #RRGGBB");
      return;
    }
    customArErr.set("");
    customArHex.set(norm);
    onApply({ arTint: norm }, `AR HUD: ${norm}`);
  };
  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          THEME
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            padding: 14,
            flexDirection: "column",
            gap: 10,
          }}
        >
          {(compact
            ? [THEMES.slice(0, 2), THEMES.slice(2, 4), THEMES.slice(4, 6)]
            : [THEMES.slice(0, 3), THEMES.slice(3, 6)]
          ).map((row, rowIdx) => (
            <View key={rowIdx} style={{ flexDirection: "row", gap: 12 }}>
              {row.map((t) => {
                const active = p.theme === t.id;
                const monoPreview = ui.isPixel || t.pixel;
                const bodyBg = ui.isPixel ? (t.id === "ar-green" ? "#020804" : "#041208") : t.body;
                const chromeBg = ui.isPixel ? (t.id === "ar-green" ? "#061D0D" : "#082411") : t.chrome;
                const accentBar = ui.isPixel ? (t.id === "ar-green" ? "#00FF41" : "#1FD44E") : t.accent;
                return (
                  <Button
                    key={t.id}
                    onPress={() => onApply({ theme: t.id }, `Theme: ${t.label}`)}
                    hoverStyle={{ backgroundColor: ui.rowHover }}
                    style={{
                      flex: 1,
                      padding: 8,
                      borderRadius: 10,
                      backgroundColor: active ? ui.navActive : "transparent",
                      borderWidth: 2,
                      borderColor: active ? ui.accent : "transparent",
                      flexDirection: "column",
                      alignItems: "center",
                      gap: 8,
                    }}
                  >
                    <View
                      style={{
                        width: "100%",
                        height: 62,
                        borderRadius: 7,
                        backgroundColor: bodyBg,
                        borderWidth: 1,
                        borderColor: ui.isPixel
                          ? active
                            ? "#00FF41CC"
                            : "#00FF4144"
                          : t.pixel
                            ? "#00FF4180"
                            : t.id === "apple-light"
                              ? "#cbd0dc"
                              : t.glass
                                ? "#38bdf870"
                                : "#ffffff22",
                        overflow: "hidden",
                        flexDirection: "column",
                      }}
                    >
                      <View
                        style={{
                          height: 15,
                          paddingHorizontal: 6,
                          backgroundColor: chromeBg,
                          flexDirection: "row",
                          alignItems: "center",
                          gap: 4,
                        }}
                      >
                        <View
                          style={{
                            width: 5,
                            height: 5,
                            borderRadius: 3,
                            backgroundColor: monoPreview ? "#00FF41" : "#ff5f57",
                          }}
                        />
                        <View
                          style={{
                            width: 5,
                            height: 5,
                            borderRadius: 3,
                            backgroundColor: monoPreview ? "#18B844" : "#febc2e",
                          }}
                        />
                        <View
                          style={{
                            width: 5,
                            height: 5,
                            borderRadius: 3,
                            backgroundColor: monoPreview ? "#0C7A2B" : "#28c840",
                          }}
                        />
                      </View>
                      <View style={{ flex: 1, padding: 8, justifyContent: "space-between" }}>
                        <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
                          <View
                            style={{
                              width: "62%",
                              height: 6,
                              borderRadius: 3,
                              backgroundColor: monoPreview
                                ? "#00FF4138"
                                : t.id === "apple-light"
                                  ? "#d5d9e2"
                                  : t.glass
                                    ? "#ffffff38"
                                    : "#ffffff20",
                            }}
                          />
                          {t.glass && !ui.isPixel ? (
                            <View style={{ width: 10, height: 6, borderRadius: 3, backgroundColor: "#a855f788" }} />
                          ) : null}
                        </View>
                        <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between" }}>
                          <View style={{ width: 34, height: 10, borderRadius: 4, backgroundColor: accentBar }} />
                          {t.glass && !ui.isPixel ? (
                            <View style={{ width: 14, height: 10, borderRadius: 4, backgroundColor: "#f59e0b80" }} />
                          ) : null}
                        </View>
                      </View>
                    </View>
                    <View style={{ alignItems: "center", gap: 1 }}>
                      <Text style={{ fontSize: 14, fontWeight: active ? "600" : "500", color: ui.text }}>
                        {t.label}
                      </Text>
                      <Text style={{ fontSize: 12, color: ui.muted }}>{t.sub}</Text>
                    </View>
                  </Button>
                );
              })}
            </View>
          ))}
        </View>
      </View>

      {p.theme === "prism-glass" ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
            FROSTED GLASS MATERIAL (WIN_SET_BACKDROP)
          </Text>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 11,
              borderWidth: 1,
              borderColor: ui.hairline,
              overflow: "hidden",
            }}
          >
            <View
              style={{
                minHeight: 50,
                paddingHorizontal: 16,
                paddingVertical: 10,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
                borderBottomWidth: 1,
                borderColor: ui.hairline,
              }}
            >
              <View style={{ flex: 1, gap: 2 }}>
                <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Backdrop Style</Text>
                <Text style={{ fontSize: 13, color: ui.secondary }}>
                  Real-time multi-pass compositor blur behind window
                </Text>
              </View>
              <Segmented
                ui={ui}
                options={[
                  { id: "acrylic", label: "Acrylic" },
                  { id: "blur", label: "Blur" },
                ]}
                active={p.glassStyle ?? "acrylic"}
                onPick={(glassStyle) => onApply({ glassStyle }, `Glass: ${glassStyle}`)}
              />
            </View>

            <View
              style={{
                minHeight: 50,
                paddingHorizontal: 16,
                paddingVertical: 10,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
                borderBottomWidth: 1,
                borderColor: ui.hairline,
              }}
            >
              <View style={{ flex: 1, gap: 2 }}>
                <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Blur Radius</Text>
                <Text style={{ fontSize: 13, color: ui.secondary }}>
                  Frosted diffusion kernel strength
                </Text>
              </View>
              <Segmented
                ui={ui}
                options={[
                  { id: "8", label: "8px" },
                  { id: "18", label: "18px" },
                  { id: "28", label: "28px" },
                ]}
                active={String(p.glassRadius ?? 18)}
                onPick={(v) => onApply({ glassRadius: Number(v) }, `Blur: ${v}px`)}
              />
            </View>

            <View
              style={{
                minHeight: 54,
                paddingHorizontal: 16,
                paddingVertical: 10,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-between",
              }}
            >
              <View style={{ flex: 1, gap: 2 }}>
                <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Glass Tint</Text>
                <Text style={{ fontSize: 13, color: ui.secondary }}>
                  Same Prism liquid-glass material swatches
                </Text>
              </View>
              <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
                {GLASS_TINTS.map((gt) => {
                  const sel = (p.glassTint ?? "obsidian") === gt.id;
                  return (
                    <Button
                      key={gt.id}
                      onPress={() => onApply({ glassTint: gt.id }, `Tint: ${gt.label}`)}
                      style={{
                        width: 28,
                        height: 24,
                        borderRadius: 8,
                        backgroundColor: gt.swatch,
                        borderWidth: sel ? 2 : 1,
                        borderColor: sel ? "#ffffff" : "#ffffff44",
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                    >
                      {sel ? (
                        <View style={{ width: 7, height: 7, borderRadius: 4, backgroundColor: "#ffffff" }} />
                      ) : null}
                    </Button>
                  );
                })}
              </View>
            </View>
          </View>
        </View>
      ) : null}

      {p.theme === "ar-green" ? (
        <View style={{ flexDirection: "column", gap: 8 }}>
          <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
            AR HUD DISPLAY COLOR
          </Text>
          <View
            style={{
              backgroundColor: ui.card,
              borderRadius: 12,
              borderWidth: 1,
              borderColor: ui.hairline,
              flexDirection: "column",
              overflow: "hidden",
            }}
          >
            <View
              style={{
                paddingHorizontal: compact ? 14 : 16,
                paddingVertical: 14,
                borderBottomWidth: 1,
                borderColor: ui.hairline,
                flexDirection: "column",
                gap: 12,
              }}
            >
              <View style={{ flexDirection: "column", gap: 4 }}>
                <View
                  style={{
                    flexDirection: "row",
                    alignItems: "center",
                    justifyContent: "space-between",
                    gap: 10,
                  }}
                >
                  <Text
                    style={{
                      flex: 1,
                      minWidth: 0,
                      fontSize: 15,
                      fontWeight: "500",
                      color: ui.text,
                    }}
                  >
                    Optical Tint
                  </Text>
                  <View
                    style={{
                      flexDirection: "row",
                      alignItems: "center",
                      gap: 6,
                      paddingHorizontal: 9,
                      paddingVertical: 4,
                      borderRadius: 999,
                      backgroundColor: ui.surface,
                      borderWidth: 1,
                      borderColor: ui.hairline,
                    }}
                  >
                    <View
                      style={{
                        width: 7,
                        height: 7,
                        borderRadius: 4,
                        backgroundColor: ui.accent,
                      }}
                    />
                    <Text style={{ fontSize: 12, fontWeight: "600", color: ui.text }}>
                      {activeArSpec
                        ? `${activeArSpec.label} · ${activeArTint}`
                        : `Custom · ${activeArTint}`}
                    </Text>
                  </View>
                </View>
                <Text style={{ fontSize: 13, lineHeight: 18, color: ui.secondary }}>
                  Tints the entire monochrome AR display (default: Green #00FF00).
                </Text>
              </View>

              <View style={{ flexDirection: "column", gap: 8 }}>
                {(compact
                  ? [AR_TINTS.slice(0, 4), AR_TINTS.slice(4, 7)]
                  : [AR_TINTS]
                ).map((row, rowIdx) => (
                  <View key={rowIdx} style={{ flexDirection: "row", gap: 8 }}>
                    {row.map((tint) => {
                      const sel = activeArTint === tint.id.toUpperCase();
                      return (
                        <Button
                          key={tint.id}
                          onPress={() => {
                            customArErr.set("");
                            customArHex.set(tint.id);
                            onApply({ arTint: tint.id }, `AR HUD: ${tint.label} (${tint.id})`);
                          }}
                          hoverStyle={{ backgroundColor: sel ? ui.accent : ui.controlHover }}
                          style={{
                            flex: 1,
                            minWidth: 0,
                            height: compact ? 36 : 34,
                            paddingHorizontal: compact ? 6 : 10,
                            borderRadius: 9,
                            backgroundColor: sel ? ui.accent : ui.surface,
                            borderWidth: 1,
                            borderColor: sel ? ui.accent : ui.hairline,
                            alignItems: "center",
                            justifyContent: "center",
                          }}
                        >
                          <Text
                            numberOfLines={1}
                            style={{
                              fontSize: 13,
                              fontWeight: sel ? "700" : "500",
                              color: sel ? ui.onAccent : ui.text,
                            }}
                          >
                            {tint.label}
                          </Text>
                        </Button>
                      );
                    })}
                    {compact && row.length < 4 ? <View style={{ flex: 4 - row.length }} /> : null}
                  </View>
                ))}
              </View>
            </View>

            <View
              style={{
                minHeight: 58,
                paddingHorizontal: compact ? 14 : 16,
                paddingVertical: 14,
                flexDirection: compact ? "column" : "row",
                alignItems: compact ? "stretch" : "center",
                justifyContent: "space-between",
                gap: compact ? 12 : 16,
              }}
            >
              <View
                style={{
                  flex: compact ? undefined : 1,
                  minWidth: 0,
                  flexDirection: "column",
                  gap: 3,
                }}
              >
                <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>
                  Custom Hex Color
                </Text>
                <Text
                  style={{
                    fontSize: 13,
                    lineHeight: 18,
                    color: customArErr() ? ui.accent : ui.secondary,
                  }}
                >
                  {() => customArErr() || "Enter any #RRGGBB optical tint and press Apply."}
                </Text>
              </View>
              <View
                style={{
                  flexDirection: "row",
                  alignItems: "center",
                  gap: 8,
                  width: compact ? "100%" : undefined,
                }}
              >
                <Input
                  value={customArHex()}
                  onChange={({ value }: { value: string }) => {
                    customArHex.set(value);
                    if (customArErr()) customArErr.set("");
                  }}
                  onSubmit={({ text }: { text: string }) => submitCustomArHex(text)}
                  placeholder="#00FF00"
                  style={{
                    flex: compact ? 1 : undefined,
                    width: compact ? undefined : 114,
                    minWidth: 0,
                    height: compact ? 36 : 34,
                    backgroundColor: ui.surface,
                    borderRadius: 9,
                    borderWidth: 1,
                    borderColor: ui.hairline,
                    paddingHorizontal: 11,
                    fontSize: 13,
                    color: ui.text,
                  }}
                />
                <Button
                  onPress={() => submitCustomArHex(customArHex())}
                  hoverStyle={{ backgroundColor: ui.accent }}
                  style={{
                    height: compact ? 36 : 34,
                    paddingHorizontal: compact ? 16 : 14,
                    borderRadius: 9,
                    backgroundColor: ui.accent,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 13, fontWeight: "600", color: ui.onAccent }}>Apply</Text>
                </Button>
                <Button
                  onPress={() => {
                    customArErr.set("");
                    customArHex.set(DEFAULT_AR_TINT);
                    onApply({ arTint: DEFAULT_AR_TINT }, `AR HUD: Default Green (${DEFAULT_AR_TINT})`);
                  }}
                  hoverStyle={{ backgroundColor: ui.controlHover }}
                  style={{
                    height: compact ? 36 : 34,
                    paddingHorizontal: compact ? 14 : 12,
                    borderRadius: 9,
                    backgroundColor: ui.surface,
                    borderWidth: 1,
                    borderColor: ui.hairline,
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                >
                  <Text style={{ fontSize: 13, fontWeight: "500", color: ui.text }}>Reset</Text>
                </Button>
              </View>
            </View>
          </View>
        </View>
      ) : null}

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          ACCENT COLOR
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 12,
            borderWidth: 1,
            borderColor: ui.hairline,
            minHeight: 54,
            paddingHorizontal: compact ? 14 : 16,
            paddingVertical: 14,
            flexDirection: compact ? "column" : "row",
            alignItems: compact ? "stretch" : "center",
            justifyContent: "space-between",
            gap: compact ? 10 : 12,
          }}
        >
          <View style={{ flex: compact ? undefined : 1, minWidth: 0, flexDirection: "column", gap: 3 }}>
            <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Accent Color</Text>
            <Text style={{ fontSize: 13, lineHeight: 18, color: ui.secondary }}>
              {p.theme === "ar-green"
                ? "Driven by AR HUD Display Color above"
                : "Highlights active controls, selections, and switches"}
            </Text>
          </View>
          <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
            {p.theme === "ar-green" ? (
              <View
                style={{
                  paddingHorizontal: 10,
                  paddingVertical: 5,
                  borderRadius: 999,
                  backgroundColor: ui.surface,
                  borderWidth: 1,
                  borderColor: ui.hairline,
                  flexDirection: "row",
                  alignItems: "center",
                  gap: 7,
                }}
              >
                <View style={{ width: 8, height: 8, borderRadius: 4, backgroundColor: ui.accent }} />
                <Text style={{ fontSize: 12, fontWeight: "600", color: ui.text }}>
                  {activeArSpec
                    ? `${activeArSpec.label} · ${activeArSpec.sub}`
                    : `Custom Monochrome · ${activeArTint}`}
                </Text>
              </View>
            ) : (
              ACCENTS.map((ac) => {
                const sel = p.accent.toLowerCase() === ac.id.toLowerCase();
                return (
                  <Button
                    key={ac.id}
                    onPress={() => onApply({ accent: ac.id }, `Accent: ${ac.label}`)}
                    style={{
                      width: 24,
                      height: 24,
                      borderRadius: 12,
                      backgroundColor: ac.id,
                      borderWidth: sel ? 2 : 1,
                      borderColor: sel ? ui.text : "#00000033",
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                  >
                    {sel ? (
                      <View style={{ width: 7, height: 7, borderRadius: 4, backgroundColor: "#ffffff" }} />
                    ) : null}
                  </Button>
                );
              })
            )}
          </View>
        </View>
      </View>
    </View>
  );
}

export interface WallpaperPaneProps {
  ui: () => Palette;
  p: () => SystemPrefs;
  compact: () => boolean;
  onApply: (patch: Partial<SystemPrefs>, label: string) => void;
  onReset: () => void;
}

export function WallpaperPane({ ui, p, compact, onApply }: WallpaperPaneProps) {
  const curPreset = () =>
    (TITLE_PRESETS.find((tp) => tp.subtitle === p().desktopSubtitle)?.id ?? "ewokos") as
      | "ewokos"
      | "studio"
      | "minimal";
  const pickWallpaper = (wp: WallpaperPreset) => {
    const curWp = wallpaperById(p().wallpaperPreset);
    const patch: Partial<SystemPrefs> = { wallpaperPreset: wp.id };
    if (wp.hasWordmark) {
      patch.showDesktopTitle = false;
    } else if (curWp?.hasWordmark) {
      patch.showDesktopTitle = true;
    }
    onApply(patch, `Wallpaper: ${wp.label}`);
  };
  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui().secondary, paddingLeft: 4 }}>
          PHOTO WALLPAPERS
        </Text>
        <View
          style={{
            backgroundColor: ui().card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui().hairline,
            padding: 14,
            flexDirection: "row",
            flexWrap: "wrap",
            gap: 10,
          }}
        >
          {PHOTO_WALLPAPERS.map((wp) => {
            const active = () => p().wallpaperPreset === wp.id;
            return (
              <Button
                key={wp.id}
                onPress={() => pickWallpaper(wp)}
                hoverStyle={{ backgroundColor: ui().rowHover }}
                style={{
                  width: compact() ? 168 : 250,
                  padding: 6,
                  borderRadius: 10,
                  backgroundColor: active() ? ui().navActive : "transparent",
                  borderWidth: 2,
                  borderColor: active() ? ui().accent : "transparent",
                  flexDirection: "column",
                  gap: 6,
                }}
              >
                <View
                  style={{
                    width: "100%",
                    height: 112,
                    borderRadius: 7,
                    overflow: "hidden",
                    borderWidth: 1,
                    borderColor: "#ffffff24",
                    backgroundColor: wp.top,
                  }}
                >
                  <Image
                    src={wp.thumb ?? wp.image!}
                    style={{ width: "100%", height: "100%", objectFit: "cover" }}
                  />
                </View>
                <View style={{ paddingHorizontal: 2 }}>
                  <Text style={{ fontSize: 14, fontWeight: active() ? "600" : "500", color: ui().text }}>
                    {wp.label}
                  </Text>
                  <Text style={{ fontSize: 12, color: ui().muted }}>{wp.sub}</Text>
                </View>
              </Button>
            );
          })}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui().secondary, paddingLeft: 4 }}>
          STUDIO BACKDROPS
        </Text>
        <View
          style={{
            backgroundColor: ui().card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui().hairline,
            padding: 14,
            flexDirection: "row",
            gap: 10,
          }}
        >
          {STUDIO_WALLPAPERS.map((wp) => {
            const active = () => p().wallpaperPreset === wp.id;
            return (
              <Button
                key={wp.id}
                onPress={() => pickWallpaper(wp)}
                hoverStyle={{ backgroundColor: ui().rowHover }}
                style={{
                  flex: 1,
                  padding: 6,
                  borderRadius: 10,
                  backgroundColor: active() ? ui().navActive : "transparent",
                  borderWidth: 2,
                  borderColor: active() ? ui().accent : "transparent",
                  flexDirection: "column",
                  gap: 6,
                }}
              >
                <View
                  style={{
                    width: "100%",
                    height: 58,
                    borderRadius: 7,
                    overflow: "hidden",
                    borderWidth: 1,
                    borderColor: "#ffffff24",
                    flexDirection: "column",
                  }}
                >
                  <View style={{ flex: 1, backgroundColor: wp.top }} />
                  <View style={{ flex: 1, backgroundColor: wp.mid }} />
                  <View style={{ flex: 1, backgroundColor: wp.bot }} />
                </View>
                <View style={{ paddingHorizontal: 2 }}>
                  <Text style={{ fontSize: 14, fontWeight: active() ? "600" : "500", color: ui().text }}>
                    {wp.label}
                  </Text>
                  <Text style={{ fontSize: 12, color: ui().muted }}>{wp.sub}</Text>
                </View>
              </Button>
            );
          })}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui().secondary, paddingLeft: 4 }}>
          DESKTOP OPTIONS
        </Text>
        <View
          style={{
            backgroundColor: ui().card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui().hairline,
            overflow: "hidden",
          }}
        >
          <View
            style={{
              minHeight: 50,
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              borderBottomWidth: 1,
              borderColor: ui().hairline,
            }}
          >
            <View style={{ flex: 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui().text }}>Photo Scaling</Text>
              <Text style={{ fontSize: 13, color: ui().secondary }}>Applies to photo wallpapers</Text>
            </View>
            {() => (
              <Segmented
                ui={ui()}
                options={[
                  { id: "cover", label: "Fill" },
                  { id: "contain", label: "Fit" },
                  { id: "fill", label: "Stretch" },
                ]}
                active={p().wallpaperFit}
                onPick={(wallpaperFit) => onApply({ wallpaperFit }, `Scaling: ${wallpaperFit}`)}
              />
            )}
          </View>

          <View
            style={{
              minHeight: 50,
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              borderBottomWidth: 1,
              borderColor: ui().hairline,
            }}
          >
            <View style={{ flex: 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui().text }}>Show Desktop Title</Text>
              <Text style={{ fontSize: 13, color: ui().secondary }}>Centered EwokOS hero wordmark</Text>
            </View>
            {() => (
              <Toggle
                ui={ui()}
                on={p().showDesktopTitle}
                onToggle={() =>
                  onApply(
                    { showDesktopTitle: !p().showDesktopTitle },
                    !p().showDesktopTitle ? "Title shown" : "Title hidden",
                  )
                }
              />
            )}
          </View>

          <View
            style={{
              minHeight: 50,
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            <View style={{ flex: 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui().text }}>Wordmark Style</Text>
              <Text style={{ fontSize: 13, color: ui().secondary }}>Desktop title and subtitle preset</Text>
            </View>
            {() => (
              <Segmented
                ui={ui()}
                options={[
                  { id: "ewokos", label: "Classic" },
                  { id: "studio", label: "Studio" },
                  { id: "minimal", label: "Minimal" },
                ]}
                active={curPreset()}
                onPick={(id) => {
                  const preset = TITLE_PRESETS.find((tp) => tp.id === id) ?? TITLE_PRESETS[0];
                  onApply(
                    { desktopTitle: preset.title, desktopSubtitle: preset.subtitle, showDesktopTitle: true },
                    `Wordmark: ${preset.label}`,
                  );
                }}
              />
            )}
          </View>
        </View>
      </View>
    </View>
  );
}

export interface DockPaneProps extends PaneProps {
  shellMode?: "desktop" | "mobile" | "loading";
  switchingShell?: boolean;
  onSwitchShell?: (mode: "desktop" | "mobile") => void;
}

export function DockPane({
  ui,
  p,
  compact = false,
  shellMode = "loading",
  switchingShell = false,
  onSwitchShell,
  onApply,
  onReset,
}: DockPaneProps) {
  const mode = p.dockMode ?? "show";
  const modes: Array<{
    id: "desktop" | "mobile";
    label: string;
    sub: string;
  }> = [
    {
      id: "desktop",
      label: "Desktop",
      sub: "Multi-window · MenuBar & Dock",
    },
    {
      id: "mobile",
      label: "Mobile / Pad",
      sub: "Full-bleed · Home & Gestures",
    },
  ];
  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      {/* Live Shell / Interface Mode Switcher (Desktop <-> Mobile/Pad) */}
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
            INTERFACE MODE
          </Text>
          <Text style={{ fontSize: 12, color: switchingShell ? ui.accent : ui.muted }}>
            {switchingShell
              ? "Switching…"
              : shellMode === "loading"
                ? "Detecting…"
                : shellMode === "mobile"
                  ? "Mobile / Pad Active"
                  : "Desktop Active"}
          </Text>
        </View>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            padding: compact ? 10 : 14,
            flexDirection: "row",
            gap: compact ? 10 : 12,
          }}
        >
          {modes.map((m) => {
            const active = shellMode === m.id;
            return (
              <Button
                key={m.id}
                onPress={() => onSwitchShell?.(m.id)}
                hoverStyle={{ backgroundColor: active ? ui.rowHover : ui.surface }}
                style={{
                  flex: 1,
                  padding: compact ? 8 : 10,
                  borderRadius: 10,
                  borderWidth: active ? 2 : 1,
                  borderColor: active ? ui.accent : ui.hairline,
                  backgroundColor: active ? ui.rowHover : "transparent",
                  flexDirection: "column",
                  alignItems: "center",
                  gap: 8,
                }}
              >
                {/* Miniature Desktop vs Mobile/Pad Live Wireframe Preview */}
                <View
                  style={{
                    width: "100%",
                    height: compact ? 64 : 74,
                    borderRadius: 7,
                    backgroundColor: "#141A29",
                    borderWidth: 1,
                    borderColor: "#FFFFFF22",
                    overflow: "hidden",
                    flexDirection: "column",
                    justifyContent: "space-between",
                  }}
                >
                  {m.id === "desktop" ? (
                    <>
                      {/* Top macOS MenuBar */}
                      <View
                        style={{
                          height: 10,
                          backgroundColor: "#FFFFFF18",
                          paddingHorizontal: 5,
                          flexDirection: "row",
                          alignItems: "center",
                          justifyContent: "space-between",
                        }}
                      >
                        <View style={{ width: 22, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF80" }} />
                        <View style={{ width: 14, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF55" }} />
                      </View>
                      {/* Floating Window with Traffic Lights */}
                      <View style={{ flex: 1, alignItems: "center", justifyContent: "center", paddingHorizontal: 14 }}>
                        <View
                          style={{
                            width: "76%",
                            height: 30,
                            borderRadius: 5,
                            backgroundColor: "#232A3B",
                            borderWidth: 1,
                            borderColor: "#FFFFFF28",
                            padding: 4,
                            gap: 4,
                          }}
                        >
                          <View style={{ flexDirection: "row", gap: 3 }}>
                            <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: "#FF5F57" }} />
                            <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: "#FEBC2E" }} />
                            <View style={{ width: 4, height: 4, borderRadius: 2, backgroundColor: "#28C840" }} />
                          </View>
                          <View style={{ width: "65%", height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF35" }} />
                        </View>
                      </View>
                      {/* Translucent Floating Dock */}
                      <View style={{ alignItems: "center", paddingBottom: 4 }}>
                        <View
                          style={{
                            height: 11,
                            paddingHorizontal: 6,
                            borderRadius: 5,
                            backgroundColor: "#FFFFFF26",
                            borderWidth: 1,
                            borderColor: "#FFFFFF38",
                            flexDirection: "row",
                            alignItems: "center",
                            gap: 3,
                          }}
                        >
                          <View style={{ width: 5, height: 5, borderRadius: 1.5, backgroundColor: ui.accent }} />
                          <View style={{ width: 5, height: 5, borderRadius: 1.5, backgroundColor: "#F43F5E" }} />
                          <View style={{ width: 5, height: 5, borderRadius: 1.5, backgroundColor: "#38BDF8" }} />
                          <View style={{ width: 5, height: 5, borderRadius: 1.5, backgroundColor: "#94A3B8" }} />
                        </View>
                      </View>
                    </>
                  ) : (
                    <>
                      {/* Top iOS Status Bar */}
                      <View
                        style={{
                          height: 10,
                          paddingHorizontal: 6,
                          flexDirection: "row",
                          alignItems: "center",
                          justifyContent: "space-between",
                        }}
                      >
                        <View style={{ width: 12, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF90" }} />
                        <View style={{ width: 12, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF70" }} />
                      </View>
                      {/* Edge-to-Edge Full-Bleed App Canvas */}
                      <View
                        style={{
                          flex: 1,
                          backgroundColor: "#232A3B",
                          paddingHorizontal: 8,
                          paddingVertical: 6,
                          justifyContent: "center",
                          gap: 5,
                        }}
                      >
                        <View style={{ width: "55%", height: 4, borderRadius: 2, backgroundColor: ui.accent }} />
                        <View style={{ width: "85%", height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF38" }} />
                        <View style={{ width: "68%", height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFF24" }} />
                      </View>
                      {/* Bottom iOS Home Indicator Pill */}
                      <View style={{ height: 9, alignItems: "center", justifyContent: "center", backgroundColor: "#232A3B" }}>
                        <View style={{ width: 28, height: 3, borderRadius: 1.5, backgroundColor: "#FFFFFFA8" }} />
                      </View>
                    </>
                  )}
                </View>

                <View style={{ alignItems: "center", gap: 2 }}>
                  <Text style={{ fontSize: 14, fontWeight: "600", color: ui.text }}>{m.label}</Text>
                  <Text
                    numberOfLines={1}
                    style={{ fontSize: compact ? 11 : 12, color: ui.secondary }}
                  >
                    {m.sub}
                  </Text>
                </View>
              </Button>
            );
          })}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between", paddingHorizontal: 4 }}>
          <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary }}>
            DOCK VISIBILITY
          </Text>
          {shellMode === "mobile" ? (
            <Text style={{ fontSize: 12, color: ui.muted }}>Desktop Mode only</Text>
          ) : null}
        </View>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          <View
            style={{
              minHeight: 52,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 10,
              flexDirection: compact ? "column" : "row",
              alignItems: compact ? "flex-start" : "center",
              justifyContent: "space-between",
              gap: compact ? 8 : 12,
              borderBottomWidth: 1,
              borderColor: ui.hairline,
            }}
          >
            <View style={{ flex: compact ? undefined : 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Dock Display Mode</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>
                Always visible, auto-reveal at bottom edge, or hidden
              </Text>
            </View>
            <Segmented
              ui={ui}
              options={[
                { id: "show", label: "Show" },
                { id: "auto-hide", label: "Auto-Hide" },
                { id: "hidden", label: "Hidden" },
              ]}
              active={mode}
              onPick={(dockMode) =>
                onApply(
                  { dockMode },
                  dockMode === "show"
                    ? "Dock: Always Show"
                    : dockMode === "auto-hide"
                      ? "Dock: Auto-Hide"
                      : "Dock: Hidden",
                )
              }
            />
          </View>

          <View
            style={{
              minHeight: 52,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
              gap: 12,
            }}
          >
            <View style={{ flex: 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>
                Automatically Hide and Show the Dock
              </Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>
                Slide Dock away when idle; move pointer to bottom edge to reveal
              </Text>
            </View>
            <Toggle
              ui={ui}
              on={mode === "auto-hide"}
              onToggle={() => {
                const nextMode = mode === "auto-hide" ? "show" : "auto-hide";
                onApply(
                  { dockMode: nextMode },
                  nextMode === "auto-hide" ? "Dock: Auto-Hide" : "Dock: Always Show",
                );
              }}
            />
          </View>
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          SHELL CHROME
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            overflow: "hidden",
          }}
        >
          <View
            style={{
              minHeight: 52,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 10,
              flexDirection: compact ? "column" : "row",
              alignItems: compact ? "flex-start" : "center",
              justifyContent: "space-between",
              gap: compact ? 8 : 12,
              borderBottomWidth: 1,
              borderColor: ui.hairline,
            }}
          >
            <View style={{ flex: compact ? undefined : 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Menu Bar Style</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Follow active theme or lock dark/light</Text>
            </View>
            <Segmented
              ui={ui}
              options={[
                { id: "auto", label: "Auto" },
                { id: "dark", label: "Dark" },
                { id: "light", label: "Light" },
              ]}
              active={p.menuBarStyle}
              onPick={(menuBarStyle) => onApply({ menuBarStyle }, `Menu Bar: ${menuBarStyle}`)}
            />
          </View>

          <View
            style={{
              minHeight: 52,
              paddingHorizontal: compact ? 14 : 16,
              paddingVertical: 10,
              flexDirection: compact ? "column" : "row",
              alignItems: compact ? "flex-start" : "center",
              justifyContent: "space-between",
              gap: compact ? 8 : 12,
            }}
          >
            <View style={{ flex: compact ? undefined : 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Dock Glass Style</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Tint of the floating bottom Dock pill</Text>
            </View>
            <Segmented
              ui={ui}
              options={[
                { id: "auto", label: "Auto" },
                { id: "dark", label: "Dark" },
                { id: "light", label: "Light" },
              ]}
              active={p.dockStyle}
              onPick={(dockStyle) => onApply({ dockStyle }, `Dock: ${dockStyle}`)}
            />
          </View>
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          RESTORE
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            minHeight: 54,
            paddingHorizontal: 16,
            paddingVertical: 10,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
          }}
        >
          <View style={{ flex: 1, gap: 2 }}>
            <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Reset Desktop Appearance</Text>
            <Text style={{ fontSize: 13, color: ui.secondary }}>
              Restore Dark theme, Tatooine Sunset wallpaper, and Auto glass bars
            </Text>
          </View>
          <Button
            onPress={onReset}
            hoverStyle={{ backgroundColor: ui.controlHover }}
            style={{
              height: 38,
              paddingHorizontal: 14,
              borderRadius: 7,
              backgroundColor: ui.control,
              alignItems: "center",
              justifyContent: "center",
            }}
          >
            <Text style={{ fontSize: 14, fontWeight: "500", color: ui.text }}>Reset</Text>
          </Button>
        </View>
      </View>
    </View>
  );
}
