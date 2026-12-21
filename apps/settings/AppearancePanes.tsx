import { Image, Text, View } from "nsh";
import { Button } from "nsh/base";
import {
  ACCENTS,
  GLASS_TINTS,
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
      <View style={{ width: 20, height: 20, borderRadius: 10, backgroundColor: "#ffffff" }} />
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

export function AppearancePane({ ui, p, onApply }: PaneProps) {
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
            flexDirection: "row",
            gap: 12,
          }}
        >
          {THEMES.map((t) => {
            const active = p.theme === t.id;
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
                    backgroundColor: t.body,
                    borderWidth: 1,
                    borderColor: t.id === "apple-light" ? "#cbd0dc" : t.glass ? "#38bdf870" : "#ffffff22",
                    overflow: "hidden",
                    flexDirection: "column",
                  }}
                >
                  <View
                    style={{
                      height: 15,
                      paddingHorizontal: 6,
                      backgroundColor: t.chrome,
                      flexDirection: "row",
                      alignItems: "center",
                      gap: 4,
                    }}
                  >
                    <View style={{ width: 5, height: 5, borderRadius: 3, backgroundColor: "#ff5f57" }} />
                    <View style={{ width: 5, height: 5, borderRadius: 3, backgroundColor: "#febc2e" }} />
                    <View style={{ width: 5, height: 5, borderRadius: 3, backgroundColor: "#28c840" }} />
                  </View>
                  <View style={{ flex: 1, padding: 8, justifyContent: "space-between" }}>
                    <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
                      <View
                        style={{
                          width: "62%",
                          height: 6,
                          borderRadius: 3,
                          backgroundColor: t.id === "apple-light" ? "#d5d9e2" : t.glass ? "#ffffff38" : "#ffffff20",
                        }}
                      />
                      {t.glass ? (
                        <View style={{ width: 10, height: 6, borderRadius: 3, backgroundColor: "#a855f788" }} />
                      ) : null}
                    </View>
                    <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between" }}>
                      <View style={{ width: 30, height: 10, borderRadius: 4, backgroundColor: t.accent }} />
                      {t.glass ? (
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

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          ACCENT COLOR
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
          <View style={{ flex: 1, flexDirection: "column", gap: 2 }}>
            <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Accent Color</Text>
            <Text style={{ fontSize: 13, color: ui.secondary }}>
              Highlights active controls, selections, and switches
            </Text>
          </View>
          <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
            {ACCENTS.map((ac) => {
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
            })}
          </View>
        </View>
      </View>
    </View>
  );
}

export function WallpaperPane({ ui, p, onApply }: PaneProps) {
  const curPreset = (TITLE_PRESETS.find((tp) => tp.subtitle === p.desktopSubtitle)?.id ?? "ewokos") as
    | "ewokos"
    | "studio"
    | "minimal";
  const curWp = wallpaperById(p.wallpaperPreset);
  const pickWallpaper = (wp: WallpaperPreset) => {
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
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          PHOTO WALLPAPERS
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            padding: 14,
            flexDirection: "row",
            flexWrap: "wrap",
            gap: 10,
          }}
        >
          {PHOTO_WALLPAPERS.map((wp) => {
            const active = p.wallpaperPreset === wp.id;
            return (
              <Button
                key={wp.id}
                onPress={() => pickWallpaper(wp)}
                hoverStyle={{ backgroundColor: ui.rowHover }}
                style={{
                  width: 250,
                  padding: 6,
                  borderRadius: 10,
                  backgroundColor: active ? ui.navActive : "transparent",
                  borderWidth: 2,
                  borderColor: active ? ui.accent : "transparent",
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
                  <Text style={{ fontSize: 14, fontWeight: active ? "600" : "500", color: ui.text }}>
                    {wp.label}
                  </Text>
                  <Text style={{ fontSize: 12, color: ui.muted }}>{wp.sub}</Text>
                </View>
              </Button>
            );
          })}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          STUDIO BACKDROPS
        </Text>
        <View
          style={{
            backgroundColor: ui.card,
            borderRadius: 11,
            borderWidth: 1,
            borderColor: ui.hairline,
            padding: 14,
            flexDirection: "row",
            gap: 10,
          }}
        >
          {STUDIO_WALLPAPERS.map((wp) => {
            const active = p.wallpaperPreset === wp.id;
            return (
              <Button
                key={wp.id}
                onPress={() => pickWallpaper(wp)}
                hoverStyle={{ backgroundColor: ui.rowHover }}
                style={{
                  flex: 1,
                  padding: 6,
                  borderRadius: 10,
                  backgroundColor: active ? ui.navActive : "transparent",
                  borderWidth: 2,
                  borderColor: active ? ui.accent : "transparent",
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
                  <Text style={{ fontSize: 14, fontWeight: active ? "600" : "500", color: ui.text }}>
                    {wp.label}
                  </Text>
                  <Text style={{ fontSize: 12, color: ui.muted }}>{wp.sub}</Text>
                </View>
              </Button>
            );
          })}
        </View>
      </View>

      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          DESKTOP OPTIONS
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
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Photo Scaling</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Applies to photo wallpapers</Text>
            </View>
            <Segmented
              ui={ui}
              options={[
                { id: "cover", label: "Fill" },
                { id: "contain", label: "Fit" },
                { id: "fill", label: "Stretch" },
              ]}
              active={p.wallpaperFit}
              onPick={(wallpaperFit) => onApply({ wallpaperFit }, `Scaling: ${wallpaperFit}`)}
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
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Show Desktop Title</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Centered EwokOS hero wordmark</Text>
            </View>
            <Toggle
              ui={ui}
              on={p.showDesktopTitle}
              onToggle={() =>
                onApply(
                  { showDesktopTitle: !p.showDesktopTitle },
                  !p.showDesktopTitle ? "Title shown" : "Title hidden",
                )
              }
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
            }}
          >
            <View style={{ flex: 1, gap: 2 }}>
              <Text style={{ fontSize: 15, fontWeight: "500", color: ui.text }}>Wordmark Style</Text>
              <Text style={{ fontSize: 13, color: ui.secondary }}>Desktop title and subtitle preset</Text>
            </View>
            <Segmented
              ui={ui}
              options={[
                { id: "ewokos", label: "Classic" },
                { id: "studio", label: "Studio" },
                { id: "minimal", label: "Minimal" },
              ]}
              active={curPreset}
              onPick={(id) => {
                const preset = TITLE_PRESETS.find((tp) => tp.id === id) ?? TITLE_PRESETS[0];
                onApply(
                  { desktopTitle: preset.title, desktopSubtitle: preset.subtitle, showDesktopTitle: true },
                  `Wordmark: ${preset.label}`,
                );
              }}
            />
          </View>
        </View>
      </View>
    </View>
  );
}

export function DockPane({ ui, p, onApply, onReset }: PaneProps) {
  const mode = p.dockMode ?? "show";
  return (
    <View style={{ flexDirection: "column", gap: 18 }}>
      <View style={{ flexDirection: "column", gap: 8 }}>
        <Text style={{ fontSize: 14, fontWeight: "600", color: ui.secondary, paddingLeft: 4 }}>
          DOCK VISIBILITY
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
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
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
              paddingHorizontal: 16,
              paddingVertical: 10,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            <View style={{ flex: 1, gap: 2 }}>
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
