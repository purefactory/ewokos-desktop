// Shared desktop wallpaper catalog used by both `apps/desktop` and `apps/settings`.
// Photo wallpapers live under `/usr/system/wallpapers/` (packaged from
// `deploy/assets/wallpapers/`).

export interface WallpaperPreset {
  id: string;
  label: string;
  sub: string;
  /** VFS path for photo wallpapers; omitted for solid/studio backdrops. */
  image?: string;
  /** Bundled lightweight preview asset URI (`asset:/wp_*.jpg`) for Settings cards. */
  thumb?: string;
  /** True when the artwork already renders an "EWOKOS" wordmark. */
  hasWordmark?: boolean;
  /** True when the top edge is light so transparent MenuBar uses dark ink. */
  isLight?: boolean;
  /** Preview / studio fallback palette stops. */
  top: string;
  mid: string;
  bot: string;
}

export const WALLPAPERS: readonly WallpaperPreset[] = [
  {
    id: "starwars",
    label: "Tatooine Sunset",
    sub: "Photo · Classic",
    image: "/usr/system/wallpapers/starwars.jpg",
    thumb: "asset:/wp_starwars.jpg",
    top: "#1b2436",
    mid: "#6e463b",
    bot: "#c77d48",
  },
  {
    id: "pastoral-h",
    label: "Pastoral Sunset",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/a_h.jpeg",
    thumb: "asset:/wp_pastoral_h.jpg",
    hasWordmark: true,
    top: "#4a5a96",
    mid: "#d49068",
    bot: "#5d7a47",
  },
  {
    id: "pastoral-v",
    label: "Pastoral Sunset",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/a_v.jpeg",
    thumb: "asset:/wp_pastoral_v.jpg",
    hasWordmark: true,
    top: "#43558f",
    mid: "#d89566",
    bot: "#627f48",
  },
  {
    id: "metropolis-h",
    label: "Neo Metropolis",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/b_h.jpeg",
    thumb: "asset:/wp_metropolis_h.jpg",
    hasWordmark: true,
    top: "#2f385c",
    mid: "#c87a52",
    bot: "#2f434a",
  },
  {
    id: "metropolis-v",
    label: "Neo Metropolis",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/b_v.jpeg",
    thumb: "asset:/wp_metropolis_v.jpg",
    hasWordmark: true,
    top: "#2c355a",
    mid: "#cc7d50",
    bot: "#324449",
  },
  {
    id: "endor-h",
    label: "Endor Canopy",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/c_h.jpeg",
    thumb: "asset:/wp_endor_h.jpg",
    hasWordmark: true,
    top: "#33353d",
    mid: "#835e49",
    bot: "#483f39",
  },
  {
    id: "endor-v",
    label: "Endor Canopy",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/c_v.jpeg",
    thumb: "asset:/wp_endor_v.jpg",
    hasWordmark: true,
    top: "#282c37",
    mid: "#8c6552",
    bot: "#393a3b",
  },
  {
    id: "mecha-h",
    label: "Mecha Shipyard",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/d_h.jpeg",
    thumb: "asset:/wp_mecha_h.jpg",
    hasWordmark: true,
    top: "#5a4a57",
    mid: "#9c674e",
    bot: "#483a35",
  },
  {
    id: "mecha-v",
    label: "Mecha Shipyard",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/d_v.jpeg",
    thumb: "asset:/wp_mecha_v.jpg",
    hasWordmark: true,
    top: "#54495d",
    mid: "#a57557",
    bot: "#3f3632",
  },
  {
    id: "coast-h",
    label: "Coastal Promenade",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/e_h.jpeg",
    thumb: "asset:/wp_coast_h.jpg",
    hasWordmark: true,
    top: "#a08da1",
    mid: "#ce9c7d",
    bot: "#986a57",
  },
  {
    id: "coast-v",
    label: "Coastal Promenade",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/e_v.jpeg",
    thumb: "asset:/wp_coast_v.jpg",
    hasWordmark: true,
    top: "#907c8e",
    mid: "#cb9978",
    bot: "#6b4732",
  },
  {
    id: "cove-h",
    label: "Tropical Cove",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/f_h.jpeg",
    thumb: "asset:/wp_cove_h.jpg",
    hasWordmark: true,
    top: "#907e8c",
    mid: "#9b7a5a",
    bot: "#5e4b32",
  },
  {
    id: "cove-v",
    label: "Tropical Cove",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/f_v.jpeg",
    thumb: "asset:/wp_cove_v.jpg",
    hasWordmark: true,
    top: "#917d87",
    mid: "#aa8965",
    bot: "#705d3d",
  },
  {
    id: "starfighter-v",
    label: "Orbital Dogfight",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/g_v.jpeg",
    thumb: "asset:/wp_starfighter_v.jpg",
    top: "#1f2e3d",
    mid: "#7d6852",
    bot: "#3a3632",
  },
  {
    id: "aurora-v",
    label: "Arctic Aurora",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/h_v.jpeg",
    thumb: "asset:/wp_aurora_v.jpg",
    top: "#102138",
    mid: "#3e8b76",
    bot: "#1a3b45",
  },
  {
    id: "spring-v",
    label: "Spring Blossom",
    sub: "Seasons · Portrait",
    image: "/usr/system/wallpapers/i0_v.jpeg",
    thumb: "asset:/wp_spring_v.jpg",
    isLight: true,
    top: "#d6e0e6",
    mid: "#ece5d8",
    bot: "#6c8c4c",
  },
  {
    id: "summer-v",
    label: "Summer Dusk",
    sub: "Seasons · Portrait",
    image: "/usr/system/wallpapers/i1_v.jpeg",
    thumb: "asset:/wp_summer_v.jpg",
    isLight: true,
    top: "#c4b6bc",
    mid: "#eab89a",
    bot: "#58603a",
  },
  {
    id: "autumn-v",
    label: "Autumn Mist",
    sub: "Seasons · Portrait",
    image: "/usr/system/wallpapers/i2_v.jpeg",
    thumb: "asset:/wp_autumn_v.jpg",
    isLight: true,
    top: "#ddd3c3",
    mid: "#e9d4b4",
    bot: "#7a5e3c",
  },
  {
    id: "winter-v",
    label: "Winter Pines",
    sub: "Seasons · Portrait",
    image: "/usr/system/wallpapers/i3_v.jpeg",
    thumb: "asset:/wp_winter_v.jpg",
    isLight: true,
    top: "#c7d6e6",
    mid: "#e6eaee",
    bot: "#7b8fa3",
  },
  {
    id: "cosmos-h",
    label: "Ringed Cosmos",
    sub: "Photo · Landscape",
    image: "/usr/system/wallpapers/i5_v.jpeg",
    thumb: "asset:/wp_cosmos_h.jpg",
    top: "#080d16",
    mid: "#1d293e",
    bot: "#101a1d",
  },
  {
    id: "cosmos-v",
    label: "Ringed Cosmos",
    sub: "Photo · Portrait",
    image: "/usr/system/wallpapers/i4_v.jpeg",
    thumb: "asset:/wp_cosmos_v.jpg",
    top: "#080d16",
    mid: "#1d293e",
    bot: "#101a1d",
  },
  {
    id: "win11-bloom",
    label: "Windows 11 Bloom",
    sub: "Fluent · Dark",
    image: "/usr/system/wallpapers/win11_bloom.jpg",
    thumb: "asset:/wp_win11_bloom.jpg",
    top: "#030814",
    mid: "#103A88",
    bot: "#050E22",
  },
  {
    id: "deep-space",
    label: "Deep Space",
    sub: "Obsidian Studio",
    top: "#090d16",
    mid: "#13203a",
    bot: "#1c3158",
  },
  {
    id: "aurora-night",
    label: "Aurora Night",
    sub: "Nordic Teal",
    top: "#071819",
    mid: "#0f3336",
    bot: "#1a5659",
  },
  {
    id: "silver-mist",
    label: "Silver Mist",
    sub: "Light Studio",
    isLight: true,
    top: "#dce5f4",
    mid: "#e6ecf6",
    bot: "#f1f4f9",
  },
  {
    id: "ocean-dusk",
    label: "Ocean Dusk",
    sub: "Indigo Violet",
    top: "#10162b",
    mid: "#241d46",
    bot: "#3a2968",
  },
] as const;

export const PHOTO_WALLPAPERS: readonly WallpaperPreset[] = WALLPAPERS.filter((w) => Boolean(w.image));
export const STUDIO_WALLPAPERS: readonly WallpaperPreset[] = WALLPAPERS.filter((w) => !w.image);

export function wallpaperById(id: string): WallpaperPreset | undefined {
  return WALLPAPERS.find((w) => w.id === id);
}

export function wallpaperIdForPath(path: string | undefined | null): string | undefined {
  if (!path) return undefined;
  return WALLPAPERS.find((w) => w.image === path)?.id;
}

export function wallpaperImageFor(id: string, fallbackStarwarsImage?: string): string | null {
  const wp = wallpaperById(id);
  if (wp?.image) {
    if (wp.id === "starwars" && fallbackStarwarsImage) return fallbackStarwarsImage;
    return wp.image;
  }
  return null;
}

export function isPhotoWallpaper(id: string): boolean {
  return Boolean(wallpaperById(id)?.image);
}
