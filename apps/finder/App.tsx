// Finder — standard Apple macOS Dark Mode HIG file browser for EwokOS
// running natively on `/bin/nsh` with direct EwokOS VFS & app launching.

import { host, Image, mount, Scroll, signal, Text, View } from "nsh";
import { Input } from "nsh/base";
import { Window } from "nsh/desktop";
import { createResponsive } from "./shared/responsive";
import { setupAppState } from "./shared/state";
import { createThemeStore, resolveTokens, type ThemeTokens } from "./shared/theme";

function svgUri(inner: string, viewBox = "0 0 24 24"): string {
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="${viewBox}" fill="none">${inner}</svg>`;
  return `data:image/svg+xml,${encodeURIComponent(svg)}`;
}

// Crisp Apple SF Symbols–style vector icons (tinted dynamically via style.tintColor).
const ICONS = {
  chevronLeft: svgUri(
    `<path d="M15.2 5.2L8.4 12l6.8 6.8" stroke="#ffffff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>`
  ),
  chevronRight: svgUri(
    `<path d="M8.8 5.2L15.6 12l-6.8 6.8" stroke="#ffffff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>`
  ),
  arrowUp: svgUri(
    `<path d="M12 19V5.5M5.8 11.4L12 5.2l6.2 6.2" stroke="#ffffff" stroke-width="2.3" stroke-linecap="round" stroke-linejoin="round"/>`
  ),
  refresh: svgUri(
    `<path d="M19.5 12a7.5 7.5 0 1 1-2.1-5.2L19.5 9" stroke="#ffffff" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M19.5 4.5V9H15" stroke="#ffffff" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/>`
  ),
  inspector: svgUri(
    `<rect x="3" y="4.5" width="18" height="15" rx="2.8" stroke="#ffffff" stroke-width="2.1"/><path d="M15 4.5v15" stroke="#ffffff" stroke-width="2.1"/>`
  ),
  sortUp: svgUri(
    `<path d="M6.5 14.8L12 9.2l5.5 5.6" stroke="#ffffff" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/>`
  ),
  sortDown: svgUri(
    `<path d="M6.5 9.2L12 14.8l5.5-5.6" stroke="#ffffff" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/>`
  ),
} as const;

// Apple macOS semantic system colors (100% opaque text colors for
// crisp EwokOS FreeType glyph rendering), dynamically switched via System Settings.
interface HigPalette {
  isLight: boolean;
  isFluent: boolean;
  controlRadius: number;
  windowBg: string;
  toolbarBg: string;
  sidebarBg: string;
  inspectorBg: string;
  groupBg: string;
  fieldBg: string;
  zebraBg: string;
  controlBg: string;
  controlHover: string;
  controlActive: string;
  rowHover: string;
  separator: string;
  hairline: string;
  controlBorder: string;
  fieldBorder: string;
  label: string;
  secondaryLabel: string;
  tertiaryLabel: string;
  disabledLabel: string;
  blue: string;
  blueHover: string;
  blueActive: string;
  onAccent: string;
  onAccentSub: string;
  onAccentPill: string;
  folderBlue: string;
  folderFill: string;
  indigo: string;
  indigoFill: string;
  teal: string;
  tealFill: string;
  purple: string;
  purpleFill: string;
  green: string;
  greenFill: string;
  orange: string;
  orangeFill: string;
  red: string;
  redFill: string;
  grayBadge: string;
  grayFill: string;
}

function higFromTokens(t: ThemeTokens): HigPalette {
  const light = t["--is-light"];
  const glass = t["--is-glass"];
  const mono = t["--is-pixel"];
  const fluent = t["--ui-style"] === "fluent";
  const acc = t["--color-accent"];
  return {
    isLight: light,
    isFluent: fluent,
    controlRadius: t["--radius-control"],
    windowBg: t["--bg-window"],
    toolbarBg: t["--bg-titlebar"],
    sidebarBg: t["--bg-sidebar"],
    inspectorBg: t["--bg-inspector"],
    groupBg: t["--bg-card"],
    fieldBg: t["--bg-field"],
    zebraBg: t["--bg-zebra"],
    controlBg: t["--bg-control"],
    controlHover: t["--bg-control-hover"],
    controlActive: t["--bg-control-active"],
    rowHover: t["--bg-hover"],
    separator: t["--border-outer"],
    hairline: t["--border-hairline"],
    controlBorder: t["--border-control"],
    fieldBorder: t["--border-hairline"],
    label: t["--text-primary"],
    secondaryLabel: t["--text-secondary"],
    tertiaryLabel: t["--text-muted"],
    disabledLabel: t["--text-disabled"],
    blue: acc,
    blueHover: acc,
    blueActive: acc,
    onAccent: t["--text-on-accent"],
    onAccentSub: mono ? "#020A04CC" : "#e8f2ff",
    onAccentPill: mono ? "#020A0424" : "#ffffff2e",
    folderBlue: mono ? "#4DFF78" : light ? "#007aff" : "#38bdf8",
    folderFill: mono ? "#00FF4128" : light ? "#e3f0ff" : glass ? "#38bdf826" : "#1a334d",
    indigo: mono ? "#2CE85B" : light ? "#5856d6" : "#818cf8",
    indigoFill: mono ? "#00FF411E" : light ? "#ececff" : glass ? "#818cf826" : "#25244a",
    teal: mono ? "#6BFF8E" : light ? "#0a84a8" : "#2dd4bf",
    tealFill: mono ? "#00FF4122" : light ? "#e0f5fa" : glass ? "#2dd4bf26" : "#17333b",
    purple: mono ? "#1EC448" : light ? "#af52de" : "#c084fc",
    purpleFill: mono ? "#00FF4118" : light ? "#f5e8fc" : glass ? "#c084fc26" : "#351e45",
    green: t["--color-success"],
    greenFill: mono ? "#00FF4124" : light ? "#e3f6e8" : glass ? "#34d39926" : "#193322",
    orange: t["--color-warning"],
    orangeFill: mono ? "#80FF9E20" : light ? "#fff1de" : glass ? "#fbbf2426" : "#3b2a14",
    red: t["--color-danger"],
    redFill: mono ? "#00CC3624" : light ? "#ffe6e8" : glass ? "#fb718526" : "#3b1b1a",
    grayBadge: mono ? "#139436" : light ? "#8e8e93" : "#48484a",
    grayFill: mono ? "#00FF4112" : light ? "#eceef2" : glass ? "#ffffff16" : "#2c2c2e",
  };
}

const themeRev = signal(0);
let hig: HigPalette = higFromTokens(resolveTokens({}));

function applyTokens(tok: ThemeTokens) {
  hig = higFromTokens(tok);
  themeRev.set(themeRev() + 1);
}

type EntryKind = "dir" | "file" | "link" | "char" | "block" | "pipe" | "unknown";
type SortKey = "name" | "kind" | "size";

interface FsEntry {
  name: string;
  kind: EntryKind;
  size: number;
  mode: number;
}

interface FsListResponse {
  ok: boolean;
  path: string;
  error?: string;
  entries?: FsEntry[];
}

interface FsReadResponse {
  ok: boolean;
  path: string;
  size?: number;
  mode?: number;
  binary?: boolean;
  truncated?: boolean;
  hex?: string;
  text?: string;
  kind?: string;
  error?: string;
}

interface SidebarPlace {
  label: string;
  path: string;
  badge: string;
  color: string;
  fill: string;
}

function getFavorites(): SidebarPlace[] {
  return [
    { label: "EwokOS", path: "/", badge: "HD", color: hig.folderBlue, fill: hig.folderFill },
    { label: "Applications", path: "/apps", badge: "APP", color: hig.green, fill: hig.greenFill },
    { label: "Binaries", path: "/bin", badge: "BIN", color: hig.indigo, fill: hig.indigoFill },
    { label: "System", path: "/etc", badge: "CFG", color: hig.orange, fill: hig.orangeFill },
    { label: "Desk Config", path: "/etc/desk", badge: "UI", color: hig.teal, fill: hig.tealFill },
    { label: "Drivers", path: "/drivers", badge: "DRV", color: hig.purple, fill: hig.purpleFill },
    { label: "Resources", path: "/usr", badge: "USR", color: hig.green, fill: hig.greenFill },
  ];
}

function getLocations(): SidebarPlace[] {
  return [
    { label: "Devices", path: "/dev", badge: "DEV", color: hig.secondaryLabel, fill: hig.grayFill },
    { label: "Temporary", path: "/tmp", badge: "TMP", color: hig.secondaryLabel, fill: hig.grayFill },
  ];
}

function joinPath(base: string, name: string): string {
  if (base === "/" || base === "") return "/" + name;
  return base.endsWith("/") ? base + name : base + "/" + name;
}

function parentPath(path: string): string {
  if (!path || path === "/") return "/";
  const trimmed = path.endsWith("/") ? path.slice(0, -1) : path;
  const idx = trimmed.lastIndexOf("/");
  if (idx <= 0) return "/";
  return trimmed.slice(0, idx);
}

function folderTitle(path: string): string {
  if (!path || path === "/") return "EwokOS";
  const parts = path.split("/").filter(Boolean);
  return parts[parts.length - 1] ?? "EwokOS";
}

function breadcrumbs(path: string): { label: string; path: string }[] {
  const out: { label: string; path: string }[] = [{ label: "EwokOS", path: "/" }];
  if (!path || path === "/") return out;
  const parts = path.split("/").filter(Boolean);
  let acc = "";
  for (const part of parts) {
    acc += "/" + part;
    out.push({ label: part, path: acc });
  }
  return out;
}

function formatBytes(bytes: number): string {
  if (bytes < 0) return "--";
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  if (bytes < 1024 * 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  return `${(bytes / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

function formatMode(mode: number, kind: EntryKind): string {
  const prefix =
    kind === "dir"
      ? "d"
      : kind === "link"
        ? "l"
        : kind === "char"
          ? "c"
          : kind === "block"
            ? "b"
            : kind === "pipe"
              ? "p"
              : "-";
  const perm = mode & 0o777;
  if (perm === 0) return `${prefix}---------`;
  const bits = (v: number) =>
    `${v & 4 ? "r" : "-"}${v & 2 ? "w" : "-"}${v & 1 ? "x" : "-"}`;
  const oct = perm.toString(8).padStart(3, "0");
  return `${prefix}${bits((perm >> 6) & 7)}${bits((perm >> 3) & 7)}${bits(perm & 7)} (0${oct})`;
}

interface EntryVisual {
  badge: string;
  kindLabel: string;
  color: string;
  fill: string;
}

interface LaunchSpec {
  kind: "nsh" | "native";
  app: string;
  label: string;
}

/** Native Desk GUI binaries under /bin (excludes pure CLI tools). */
const DESK_GUI_BINS = new Set(["taskmgr"]);

/** Non-runnable asset/source file extensions inside /apps subtrees. */
const NON_EXEC_EXTS = [
  ".json", ".txt", ".md", ".conf", ".cfg", ".rd", ".sh",
  ".ttf", ".otf", ".png", ".jpg", ".jpeg", ".svg", ".gif", ".bmp",
  ".tsx", ".ts", ".jsx", ".js", ".xwl", ".css", ".html",
];

function isGuiExecutableFile(entry: FsEntry, dirPath: string): boolean {
  if (entry.kind !== "file") return false;
  if (dirPath === "/bin") return DESK_GUI_BINS.has(entry.name);
  if (dirPath === "/apps" || dirPath.startsWith("/apps/")) {
    const lower = entry.name.toLowerCase();
    if (NON_EXEC_EXTS.some((ext) => lower.endsWith(ext))) return false;
    return (entry.mode & 0o111) !== 0 || !entry.name.includes(".");
  }
  return false;
}

function describeEntry(
  entry: FsEntry,
  dirPath: string,
  bundles?: Record<string, LaunchSpec>,
): EntryVisual {
  if (entry.kind === "dir") {
    const full = joinPath(dirPath, entry.name);
    const bundle = bundles?.[full];
    if (bundle?.kind === "nsh") {
      return { badge: "NSH", kindLabel: "NSH App", color: hig.orange, fill: hig.orangeFill };
    }
    if (bundle?.kind === "native") {
      return { badge: "APP", kindLabel: "EwokOS App", color: hig.green, fill: hig.greenFill };
    }
    return { badge: "DIR", kindLabel: "Folder", color: hig.folderBlue, fill: hig.folderFill };
  }
  if (entry.kind === "char") {
    return { badge: "CHR", kindLabel: "Character Device", color: hig.secondaryLabel, fill: hig.grayFill };
  }
  if (entry.kind === "block") {
    return { badge: "BLK", kindLabel: "Block Device", color: hig.secondaryLabel, fill: hig.grayFill };
  }
  if (entry.kind === "pipe") {
    return { badge: "PIP", kindLabel: "Named Pipe", color: hig.teal, fill: hig.tealFill };
  }
  if (entry.kind === "link") {
    return { badge: "LNK", kindLabel: "Symbolic Link", color: hig.teal, fill: hig.tealFill };
  }

  const lower = entry.name.toLowerCase();
  if (lower.endsWith(".json")) {
    return { badge: "JSON", kindLabel: "JSON Document", color: hig.orange, fill: hig.orangeFill };
  }
  if (lower.endsWith(".rd") || lower.endsWith(".sh")) {
    return { badge: "RD", kindLabel: "Init Script", color: hig.green, fill: hig.greenFill };
  }
  if (lower.endsWith(".ttf") || lower.endsWith(".otf")) {
    return { badge: "TTF", kindLabel: "TrueType Font", color: hig.purple, fill: hig.purpleFill };
  }
  if (lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".svg")) {
    return { badge: "IMG", kindLabel: "Image Asset", color: hig.teal, fill: hig.tealFill };
  }
  if (lower.endsWith(".txt") || lower.endsWith(".md") || lower.endsWith(".conf") || lower.endsWith(".cfg")) {
    return { badge: "TXT", kindLabel: "Plain Text", color: hig.green, fill: hig.greenFill };
  }
  if (
    dirPath === "/bin" ||
    dirPath === "/drivers" ||
    dirPath.startsWith("/bin/") ||
    dirPath.startsWith("/drivers/") ||
    (entry.mode & 0o111) !== 0
  ) {
    return { badge: "BIN", kindLabel: "EwokOS Executable", color: hig.indigo, fill: hig.indigoFill };
  }
  return { badge: "DOC", kindLabel: "Document", color: hig.secondaryLabel, fill: hig.grayFill };
}

function ToolbarIconButton(props: {
  icon: string;
  size?: number;
  disabled?: boolean;
  active?: boolean;
  width?: number;
  onPress: () => void;
}) {
  const iconSize = props.size ?? 15;
  return (
    <View
      role="button"
      onPress={() => {
        if (!props.disabled) props.onPress();
      }}
      style={{
        height: 28,
        width: props.width ?? 30,
        borderRadius: 6,
        backgroundColor: props.active ? hig.blue : hig.controlBg,
        borderWidth: 1,
        borderColor: props.active ? hig.blue : hig.controlBorder,
        alignItems: "center",
        justifyContent: "center",
        opacity: props.disabled ? 0.42 : 1,
      }}
      hoverStyle={
        props.disabled
          ? undefined
          : { backgroundColor: props.active ? hig.blueHover : hig.controlHover }
      }
      activeStyle={
        props.disabled
          ? undefined
          : { backgroundColor: props.active ? hig.blueActive : hig.controlActive }
      }
    >
      <Image
        src={props.icon}
        style={{
          width: iconSize,
          height: iconSize,
          tintColor: props.disabled ? hig.disabledLabel : props.active ? hig.onAccent : hig.label,
        }}
      />
    </View>
  );
}

function InspectorRow(props: { label: string; value: string; last?: boolean }) {
  return (
    <View
      style={{
        flexDirection: "row",
        justifyContent: "space-between",
        alignItems: "center",
        paddingHorizontal: 10,
        paddingVertical: 7,
        gap: 8,
        borderBottomWidth: props.last ? 0 : 1,
        borderBottomColor: hig.hairline,
      }}
    >
      <Text style={{ fontSize: 12, color: hig.tertiaryLabel }}>{props.label}</Text>
      <Text numberOfLines={1} style={{ fontSize: 12, fontWeight: "500", color: hig.label }}>{props.value}</Text>
    </View>
  );
}

function FinderApp() {
  const currentPath = signal("/");
  const history = signal<string[]>(["/"]);
  const historyIndex = signal(0);

  const entries = signal<FsEntry[]>([]);
  const loading = signal(true);
  const errorMsg = signal<string | null>(null);
  const connected = signal(false);

  const searchQuery = signal("");
  const searchFocused = signal(false);
  const sortKey = signal<SortKey>("name");
  const sortAsc = signal(true);
  const showInspector = signal(true);

  const selectedName = signal<string | null>(null);
  const previewPath = signal<string | null>(null);
  const previewLoading = signal(false);
  const previewData = signal<FsReadResponse | null>(null);
  const appBundles = signal<Record<string, LaunchSpec>>({});
  const launchStatus = signal<string | null>(null);

  let listReqSeq = 0;
  let previewReqSeq = 0;
  let statusSeq = 0;

  function showLaunchStatus(msg: string) {
    const seq = ++statusSeq;
    launchStatus.set(msg);
    setTimeout(() => {
      if (seq === statusSeq) launchStatus.set(null);
    }, 3000);
  }

  function resolveLaunch(entry: FsEntry, dir: string): LaunchSpec | null {
    const full = joinPath(dir, entry.name);
    if (entry.kind === "dir") {
      return appBundles()[full] ?? null;
    }
    if (isGuiExecutableFile(entry, dir)) {
      return { kind: "native", app: full, label: entry.name };
    }
    return null;
  }

  function launchApp(spec: LaunchSpec) {
    if (!host.available()) return;
    showLaunchStatus(`Opening ${spec.label}...`);
    host
      .call("ewok.sys.launch", { path: spec.app })
      .then(() => {
        showLaunchStatus(`Launched ${spec.label}`);
      })
      .catch((err: any) => {
        showLaunchStatus(`Launch failed: ${err?.message ?? spec.label}`);
      });
  }

  /** Detect NSH (`nsh.json`) and native EwokOS app bundles (`/apps/<name>/<name>`) under `/apps`. */
  function probeAppBundles(dir: string, list: FsEntry[], req: number) {
    if (dir !== "/apps" || !host.available()) return;
    const dirs = list.filter((e) => e.kind === "dir" && e.name !== "desktop");
    for (const d of dirs) {
      const full = joinPath(dir, d.name);
      if (appBundles()[full]) continue;
      host
        .call("ewok.fs.list", { path: full })
        .then((res: any) => {
          if (req !== listReqSeq) return;
          const kids: FsEntry[] = Array.isArray(res?.entries) ? res.entries : [];
          let spec: LaunchSpec | null = null;
          if (kids.some((k) => k.kind === "file" && k.name === "nsh.json")) {
            spec = { kind: "nsh", app: `nsh:${full}`, label: d.name };
          } else {
            const bin = kids.find((k) => k.kind === "file" && k.name === d.name);
            if (bin) {
              spec = { kind: "native", app: joinPath(full, bin.name), label: d.name };
            }
          }
          if (spec) {
            appBundles.set({ ...appBundles(), [full]: spec });
          }
        })
        .catch(() => {});
    }
  }

  function loadPreview(entry: FsEntry | null, dir: string) {
    if (!entry) {
      previewPath.set(null);
      previewData.set(null);
      previewLoading.set(false);
      return;
    }
    const full = joinPath(dir, entry.name);
    previewPath.set(full);
    if (entry.kind !== "file") {
      previewData.set(null);
      previewLoading.set(false);
      return;
    }
    if (!host.available()) {
      previewData.set(null);
      previewLoading.set(false);
      return;
    }
    const req = ++previewReqSeq;
    previewLoading.set(true);
    previewData.set(null);
    host
      .call("ewok.fs.read", { path: full, max: 6144 })
      .then((res: any) => {
        if (req !== previewReqSeq) return;
        previewData.set(res as FsReadResponse);
        previewLoading.set(false);
      })
      .catch((err: any) => {
        if (req !== previewReqSeq) return;
        previewData.set({
          ok: false,
          path: full,
          error: err?.message ?? "Failed to read file",
        });
        previewLoading.set(false);
      });
  }

  function loadDir(path: string, recordHistory: boolean) {
    const normalized = path && path.startsWith("/") ? path : "/";
    currentPath.set(normalized);
    searchQuery.set("");
    selectedName.set(null);
    previewPath.set(null);
    previewData.set(null);
    previewLoading.set(false);

    if (recordHistory) {
      const idx = historyIndex();
      const nextHist = history().slice(0, idx + 1);
      if (nextHist[nextHist.length - 1] !== normalized) {
        nextHist.push(normalized);
        history.set(nextHist);
        historyIndex.set(nextHist.length - 1);
      }
    }

    if (!host.available()) {
      loading.set(false);
      connected.set(false);
      errorMsg.set("Waiting for EwokOS VFS host connection...");
      entries.set([]);
      return;
    }

    const req = ++listReqSeq;
    loading.set(true);
    errorMsg.set(null);

    host
      .call("ewok.fs.list", { path: normalized })
      .then((res: any) => {
        if (req !== listReqSeq) return;
        connected.set(true);
        loading.set(false);
        const data = res as FsListResponse;
        if (!data || !data.ok) {
          errorMsg.set(data?.error ?? "Unable to open folder");
          entries.set([]);
          return;
        }
        const list = Array.isArray(data.entries) ? data.entries : [];
        entries.set(list);
        probeAppBundles(normalized, list, req);
      })
      .catch((err: any) => {
        if (req !== listReqSeq) return;
        loading.set(false);
        errorMsg.set(err?.message ?? "VFS request failed");
        entries.set([]);
      });
  }

  function goBack() {
    const idx = historyIndex();
    if (idx <= 0) return;
    const nextIdx = idx - 1;
    historyIndex.set(nextIdx);
    loadDir(history()[nextIdx], false);
  }

  function goForward() {
    const hist = history();
    const idx = historyIndex();
    if (idx + 1 >= hist.length) return;
    const nextIdx = idx + 1;
    historyIndex.set(nextIdx);
    loadDir(hist[nextIdx], false);
  }

  function goUp() {
    const cur = currentPath();
    if (cur === "/") return;
    loadDir(parentPath(cur), true);
  }

  function toggleSort(key: SortKey) {
    if (sortKey() === key) {
      sortAsc.set(!sortAsc());
    } else {
      sortKey.set(key);
      sortAsc.set(true);
    }
  }

  function filteredAndSorted(): FsEntry[] {
    const dir = currentPath();
    const q = searchQuery().trim().toLowerCase();
    const key = sortKey();
    const asc = sortAsc();

    const list = entries().filter((e) => {
      if (!q) return true;
      return e.name.toLowerCase().includes(q);
    });

    list.sort((a, b) => {
      // Classic macOS Finder "Keep folders on top"
      const aDir = a.kind === "dir" ? 0 : 1;
      const bDir = b.kind === "dir" ? 0 : 1;
      if (aDir !== bDir) return aDir - bDir;

      let cmp = 0;
      if (key === "name") {
        cmp = a.name.toLowerCase().localeCompare(b.name.toLowerCase());
      } else if (key === "size") {
        cmp = a.size - b.size;
      } else {
        const bundles = appBundles();
        const ka = describeEntry(a, dir, bundles).kindLabel;
        const kb = describeEntry(b, dir, bundles).kindLabel;
        cmp = ka.localeCompare(kb) || a.name.toLowerCase().localeCompare(b.name.toLowerCase());
      }
      return asc ? cmp : -cmp;
    });
    return list;
  }

  function activateEntry(entry: FsEntry, dir: string) {
    const spec = resolveLaunch(entry, dir);
    if (spec) {
      launchApp(spec);
      return;
    }
    if (entry.kind === "dir") {
      loadDir(joinPath(dir, entry.name), true);
    }
  }

  function onRowPress(entry: FsEntry, e?: { clickCount?: number }) {
    const dir = currentPath();
    if ((e?.clickCount ?? 1) >= 2) {
      activateEntry(entry, dir);
      return;
    }
    selectedName.set(entry.name);
    loadPreview(entry, dir);
  }

  function handleSearchSubmit(text?: string) {
    if (typeof text === "string") searchQuery.set(text);
    const list = filteredAndSorted();
    if (list.length === 0) {
      selectedName.set(null);
      loadPreview(null, currentPath());
      return;
    }
    const dir = currentPath();
    const cur = list.find((e) => e.name === selectedName());
    if (list.length === 1 && list[0].kind === "dir") {
      loadDir(joinPath(dir, list[0].name), true);
      return;
    }
    const target = cur ?? list[0];
    selectedName.set(target.name);
    loadPreview(target, dir);
  }

  function handleKeyDown(e: { key?: string; code?: string }) {
    const key = e?.key ?? e?.code ?? "";
    if (key === "Escape") {
      if (searchQuery().length > 0) {
        searchQuery.set("");
      }
      return;
    }
    if (searchFocused()) return;
    const list = filteredAndSorted();
    if (key === "ArrowDown" || key === "ArrowUp") {
      if (list.length === 0) return;
      const curIdx = list.findIndex((item) => item.name === selectedName());
      const nextIdx =
        key === "ArrowDown"
          ? curIdx < 0
            ? 0
            : Math.min(list.length - 1, curIdx + 1)
          : curIdx <= 0
            ? 0
            : curIdx - 1;
      const next = list[nextIdx];
      selectedName.set(next.name);
      loadPreview(next, currentPath());
      return;
    }
    if (key === "Enter") {
      const sel = list.find((item) => item.name === selectedName());
      if (sel) {
        activateEntry(sel, currentPath());
      }
      return;
    }
    if (key === "Backspace") {
      goUp();
    }
  }

  function selectSidebar(path: string) {
    if (currentPath() === path) {
      loadDir(path, false);
    } else {
      loadDir(path, true);
    }
  }

  createThemeStore({
    syncBackdrop: true,
    onChange: (tok) => applyTokens(tok),
  });

  const vp = createResponsive({
    defaultWidth: 960,
    defaultHeight: 580,
    onChange: (w) => {
      if (w < 860 && !inspectorUserToggled) {
        showInspector.set(false);
      } else if (w >= 920 && !inspectorUserToggled) {
        showInspector.set(true);
      }
    },
  });
  let inspectorUserToggled = false;
  const toggleInspector = () => {
    inspectorUserToggled = true;
    showInspector.set(!showInspector());
  };

  setupAppState<{
    cwd?: string;
    selectedName?: string | null;
    searchQuery?: string;
    sortAsc?: boolean;
  }>({
    capture: () => ({
      cwd: currentPath(),
      selectedName: selectedName(),
      searchQuery: searchQuery(),
      sortAsc: sortAsc(),
    }),
    restore: (st) => {
      if (typeof st.sortAsc === "boolean") sortAsc.set(st.sortAsc);
      if (typeof st.searchQuery === "string") searchQuery.set(st.searchQuery);
      if (typeof st.cwd === "string" && st.cwd.startsWith("/")) {
        loadDir(st.cwd, false);
      }
      if (typeof st.selectedName === "string") {
        selectedName.set(st.selectedName);
      }
    },
  });

  if (host.available()) {
    host.on("ewok.connected", () => {
      connected.set(true);
      loadDir(currentPath(), false);
    });
  }
  loadDir("/", false);

  return (
    <View
      onLayout={vp.onLayout}
      style={{ flex: 1, width: "100%", height: "100%" }}
    >
      {() => {
        void themeRev();
        const compact = vp.width() < 680;
        const showKindCol = vp.width() >= 600;
        const sidebarW = vp.width() < 920 ? 156 : 176;
        const inspectorW = vp.width() < 920 ? 210 : 236;
        const fullWidthInspector = compact && showInspector();
        return (
      <View
        onKeyDown={handleKeyDown}
        style={{
          flex: 1,
          flexDirection: "row",
          backgroundColor: hig.windowBg,
        }}
      >
        {/* ── Left Source-List Sidebar (hidden on compact phone screens) ── */}
        {!compact ? (
        <View
          style={{
            width: sidebarW,
            backgroundColor: hig.sidebarBg,
            borderRightWidth: hig.isFluent ? 0 : 1,
            borderRightColor: hig.separator,
            paddingTop: 12,
            paddingBottom: 12,
            paddingHorizontal: 8,
            flexDirection: "column",
            justifyContent: "space-between",
          }}
        >
          <View style={{ flexDirection: "column", gap: 14 }}>
            {/* Favorites Section */}
            <View style={{ flexDirection: "column", gap: 2 }}>
              <Text
                style={{
                  fontSize: 11,
                  fontWeight: "600",
                  color: hig.tertiaryLabel,
                  paddingHorizontal: 8,
                  paddingBottom: 3,
                }}
              >
                {hig.isFluent ? "Quick access" : "Favorites"}
              </Text>
              {() => {
                const cur = currentPath();
                return getFavorites().map((item) => {
                  const active = cur === item.path;
                  const fl = hig.isFluent;
                  return (
                    <View
                      role="button"
                      onPress={() => selectSidebar(item.path)}
                      style={{
                        position: "relative",
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 8,
                        paddingLeft: fl ? 11 : 8,
                        paddingRight: 8,
                        paddingVertical: 6,
                        borderRadius: fl ? 4 : 7,
                        backgroundColor: active
                          ? fl
                            ? "#FFFFFF10"
                            : hig.blue
                          : "transparent",
                      }}
                      hoverStyle={active ? undefined : { backgroundColor: hig.rowHover }}
                    >
                      {fl && active ? (
                        <View
                          style={{
                            position: "absolute",
                            left: 0,
                            top: 8,
                            width: 3,
                            height: 16,
                            borderRadius: 1.5,
                            backgroundColor: hig.blue,
                          }}
                        />
                      ) : null}
                      <View
                        style={{
                          width: 34,
                          height: 20,
                          borderRadius: fl ? 4 : 5,
                          backgroundColor: active && !fl ? hig.onAccentPill : item.fill,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        <Text
                          style={{
                            fontSize: 10,
                            fontWeight: "700",
                            color: active && !fl ? hig.onAccent : item.color,
                          }}
                        >
                          {item.badge}
                        </Text>
                      </View>
                      <Text
                        numberOfLines={1}
                        style={{
                          fontSize: 13,
                          fontWeight: active ? "600" : "500",
                          color: active && !fl ? hig.onAccent : hig.label,
                        }}
                      >
                        {item.label}
                      </Text>
                    </View>
                  );
                });
              }}
            </View>

            {/* Locations Section */}
            <View style={{ flexDirection: "column", gap: 2 }}>
              <Text
                style={{
                  fontSize: 11,
                  fontWeight: "600",
                  color: hig.tertiaryLabel,
                  paddingHorizontal: 8,
                  paddingBottom: 3,
                }}
              >
                {hig.isFluent ? "This PC" : "Locations"}
              </Text>
              {() => {
                const cur = currentPath();
                return getLocations().map((item) => {
                  const active = cur === item.path;
                  const fl = hig.isFluent;
                  return (
                    <View
                      role="button"
                      onPress={() => selectSidebar(item.path)}
                      style={{
                        position: "relative",
                        flexDirection: "row",
                        alignItems: "center",
                        gap: 8,
                        paddingLeft: fl ? 11 : 8,
                        paddingRight: 8,
                        paddingVertical: 6,
                        borderRadius: fl ? 4 : 7,
                        backgroundColor: active
                          ? fl
                            ? "#FFFFFF10"
                            : hig.blue
                          : "transparent",
                      }}
                      hoverStyle={active ? undefined : { backgroundColor: hig.rowHover }}
                    >
                      {fl && active ? (
                        <View
                          style={{
                            position: "absolute",
                            left: 0,
                            top: 8,
                            width: 3,
                            height: 16,
                            borderRadius: 1.5,
                            backgroundColor: hig.blue,
                          }}
                        />
                      ) : null}
                      <View
                        style={{
                          width: 34,
                          height: 20,
                          borderRadius: fl ? 4 : 5,
                          backgroundColor: active && !fl ? hig.onAccentPill : item.fill,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        <Text
                          style={{
                            fontSize: 10,
                            fontWeight: "700",
                            color: active && !fl ? hig.onAccent : item.color,
                          }}
                        >
                          {item.badge}
                        </Text>
                      </View>
                      <Text
                        numberOfLines={1}
                        style={{
                          fontSize: 13,
                          fontWeight: active ? "600" : "500",
                          color: active && !fl ? hig.onAccent : hig.label,
                        }}
                      >
                        {item.label}
                      </Text>
                    </View>
                  );
                });
              }}
            </View>
          </View>

          {/* Bottom Volume Card */}
          <View
            style={{
              backgroundColor: hig.groupBg,
              borderRadius: 9,
              borderWidth: 1,
              borderColor: hig.separator,
              paddingHorizontal: 10,
              paddingVertical: 8,
              flexDirection: "column",
              gap: 3,
            }}
          >
            <View style={{ flexDirection: "row", alignItems: "center", gap: 7 }}>
              {() => (
                <View
                  style={{
                    width: 8,
                    height: 8,
                    borderRadius: 4,
                    backgroundColor: connected() ? hig.green : hig.orange,
                  }}
                />
              )}
              <Text style={{ fontSize: 13, fontWeight: "600", color: hig.label }}>
                EwokOS HD
              </Text>
            </View>
            <Text style={{ fontSize: 11, color: hig.secondaryLabel }}>
              {() => (connected() ? "ext3 · Live VFS Ready" : "Connecting to VFS...")}
            </Text>
          </View>
        </View>
        ) : null}

        {/* ── Right Content Column (Toolbar + List/Inspector + Path Bar) ── */}
        <View style={{ flex: 1, minWidth: 0, flexDirection: "column", backgroundColor: hig.windowBg }}>
          {/* Unified Toolbar (adapts to compact 2-row iOS Files header on phones) */}
          <View
            style={{
              backgroundColor: hig.toolbarBg,
              borderBottomWidth: 1,
              borderBottomColor: hig.separator,
              paddingHorizontal: compact ? 10 : 12,
              paddingVertical: compact ? 8 : 0,
              height: compact ? undefined : 46,
              flexDirection: compact ? "column" : "row",
              alignItems: compact ? "stretch" : "center",
              justifyContent: "space-between",
              gap: 8,
            }}
          >
            {/* Left: Back / Forward / Up SVG Icon Controls + Folder Title */}
            <View style={{ flexDirection: "row", alignItems: "center", justifyContent: "space-between", gap: 6 }}>
              <View style={{ flexDirection: "row", alignItems: "center", gap: 6, flex: 1, minWidth: 0 }}>
                {() => (
                  <ToolbarIconButton
                    icon={ICONS.chevronLeft}
                    size={15}
                    width={30}
                    disabled={historyIndex() <= 0}
                    onPress={goBack}
                  />
                )}
                {!compact ? (
                  () => (
                    <ToolbarIconButton
                      icon={ICONS.chevronRight}
                      size={15}
                      width={30}
                      disabled={historyIndex() + 1 >= history().length}
                      onPress={goForward}
                    />
                  )
                ) : null}
                {() => (
                  <ToolbarIconButton
                    icon={ICONS.arrowUp}
                    size={15}
                    width={30}
                    disabled={currentPath() === "/"}
                    onPress={goUp}
                  />
                )}
                <View style={{ width: 4 }} />
                <Text numberOfLines={1} style={{ fontSize: 15, fontWeight: "700", color: hig.label, flex: 1 }}>
                  {() => folderTitle(currentPath())}
                </Text>
              </View>

              {compact ? (
                <View style={{ flexDirection: "row", alignItems: "center", gap: 6 }}>
                  <ToolbarIconButton
                    icon={ICONS.refresh}
                    size={15}
                    width={30}
                    onPress={() => loadDir(currentPath(), false)}
                  />
                  {() => (
                    <ToolbarIconButton
                      icon={ICONS.inspector}
                      size={15}
                      width={30}
                      active={showInspector()}
                      onPress={toggleInspector}
                    />
                  )}
                </View>
              ) : null}
            </View>

            {/* Right (or Row 2 on compact): Search Filter + Refresh + Inspector Toggle */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: 6 }}>
              <Input
                value={searchQuery()}
                onChange={({ value }: { value: string }) => searchQuery.set(value)}
                onSubmit={({ text }: { text: string }) => handleSearchSubmit(text)}
                onFocus={() => searchFocused.set(true)}
                onBlur={() => searchFocused.set(false)}
                placeholder="Filter folder..."
                style={{
                  flex: compact ? 1 : undefined,
                  width: compact ? undefined : vp.width() < 920 ? 132 : 176,
                  height: 30,
                  backgroundColor: hig.fieldBg,
                  borderRadius: 6,
                  borderWidth: 1,
                  borderColor: hig.fieldBorder,
                  paddingHorizontal: 9,
                  fontSize: 13,
                  color: hig.label,
                }}
              />
              {() =>
                searchQuery().length > 0 ? (
                  <View
                    role="button"
                    accessibilityLabel="Clear filter"
                    onPress={() => searchQuery.set("")}
                    style={{
                      width: 26,
                      height: 26,
                      borderRadius: 6,
                      backgroundColor: hig.controlBg,
                      borderWidth: 1,
                      borderColor: hig.controlBorder,
                      alignItems: "center",
                      justifyContent: "center",
                    }}
                    hoverStyle={{ backgroundColor: hig.controlHover }}
                  >
                    <Text style={{ fontSize: 13, fontWeight: "600", color: hig.secondaryLabel }}>
                      ×
                    </Text>
                  </View>
                ) : null
              }
              {!compact ? (
                <>
                  <ToolbarIconButton
                    icon={ICONS.refresh}
                    size={15}
                    width={30}
                    onPress={() => loadDir(currentPath(), false)}
                  />
                  {() => (
                    <ToolbarIconButton
                      icon={ICONS.inspector}
                      size={15}
                      width={30}
                      active={showInspector()}
                      onPress={toggleInspector}
                    />
                  )}
                </>
              ) : null}
            </View>

            {/* Compact Phone Quick-Location Chips (replaces left sidebar) */}
            {compact ? (
              <Scroll horizontal={true} scrollbar={false} style={{ width: "100%", height: 32 }}>
                <View style={{ flexDirection: "row", alignItems: "center", gap: 6, paddingRight: 8 }}>
                  {[...getFavorites(), ...getLocations()].map((item) => {
                    const active = currentPath() === item.path;
                    return (
                      <View
                        key={item.path}
                        role="button"
                        onPress={() => {
                          if (fullWidthInspector) showInspector.set(false);
                          selectSidebar(item.path);
                        }}
                        style={{
                          paddingHorizontal: 10,
                          height: 28,
                          flexShrink: 0,
                          borderRadius: 14,
                          backgroundColor: active ? hig.blue : hig.controlBg,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                      >
                        <Text
                          numberOfLines={1}
                          style={{
                            fontSize: 12,
                            fontWeight: active ? "600" : "500",
                            color: active ? hig.onAccent : hig.label,
                          }}
                        >
                          {item.label}
                        </Text>
                      </View>
                    );
                  })}
                </View>
              </Scroll>
            ) : null}
          </View>

          {/* Main Split Workspace: File List + Quick Look Inspector */}
          <View style={{ flex: 1, flexDirection: "row", minWidth: 0 }}>
            {/* ── File List Column (hidden only when compact full-width Inspector is active) ── */}
            {!fullWidthInspector ? (
            <View style={{ flex: 1, minWidth: 0, flexDirection: "column" }}>
              {/* Sortable Column Headers */}
              <View
                style={{
                  height: 30,
                  backgroundColor: hig.toolbarBg,
                  borderBottomWidth: 1,
                  borderBottomColor: hig.separator,
                  paddingHorizontal: 14,
                  flexDirection: "row",
                  alignItems: "center",
                }}
              >
                <View
                  role="button"
                  onPress={() => toggleSort("name")}
                  style={{ flex: 1, flexDirection: "row", alignItems: "center", gap: 4 }}
                >
                  <Text style={{ fontSize: 12, fontWeight: "600", color: hig.secondaryLabel }}>
                    Name
                  </Text>
                  {() =>
                    sortKey() === "name" ? (
                      <Image
                        src={sortAsc() ? ICONS.sortUp : ICONS.sortDown}
                        style={{ width: 12, height: 12, tintColor: hig.secondaryLabel }}
                      />
                    ) : null
                  }
                </View>
                {showKindCol ? (
                <View
                  role="button"
                  onPress={() => toggleSort("kind")}
                  style={{ width: 132, flexDirection: "row", alignItems: "center", gap: 4 }}
                >
                  <Text style={{ fontSize: 12, fontWeight: "600", color: hig.secondaryLabel }}>
                    Kind
                  </Text>
                  {() =>
                    sortKey() === "kind" ? (
                      <Image
                        src={sortAsc() ? ICONS.sortUp : ICONS.sortDown}
                        style={{ width: 12, height: 12, tintColor: hig.secondaryLabel }}
                      />
                    ) : null
                  }
                </View>
                ) : null}
                <View
                  role="button"
                  onPress={() => toggleSort("size")}
                  style={{ width: 74, flexDirection: "row", alignItems: "center", justifyContent: "flex-end", gap: 4 }}
                >
                  <Text style={{ fontSize: 12, fontWeight: "600", color: hig.secondaryLabel }}>
                    Size
                  </Text>
                  {() =>
                    sortKey() === "size" ? (
                      <Image
                        src={sortAsc() ? ICONS.sortUp : ICONS.sortDown}
                        style={{ width: 12, height: 12, tintColor: hig.secondaryLabel }}
                      />
                    ) : null
                  }
                </View>
              </View>

              {/* Scrollable Directory Entries */}
              <Scroll scrollbar={false} style={{ flex: 1, paddingHorizontal: 10, paddingVertical: 8 }}>
                {() => {
                  if (loading()) {
                    return (
                      <View
                        style={{
                          paddingVertical: 44,
                          alignItems: "center",
                          justifyContent: "center",
                          gap: 10,
                        }}
                      >
                        <Text style={{ fontSize: 19, fontWeight: "600", color: hig.label }}>
                          Reading EwokOS VFS...
                        </Text>
                        <Text style={{ fontSize: 16, color: hig.secondaryLabel }}>
                          {currentPath()}
                        </Text>
                      </View>
                    );
                  }

                  const err = errorMsg();
                  if (err) {
                    return (
                      <View
                        style={{
                          margin: 14,
                          padding: 20,
                          borderRadius: 12,
                          backgroundColor: hig.redFill,
                          borderWidth: 1,
                          borderColor: hig.red,
                          flexDirection: "column",
                          gap: 8,
                        }}
                      >
                        <Text style={{ fontSize: 19, fontWeight: "600", color: hig.label }}>
                          Cannot Open "{currentPath()}"
                        </Text>
                        <Text style={{ fontSize: 16, color: hig.secondaryLabel }}>{err}</Text>
                      </View>
                    );
                  }

                  const list = filteredAndSorted();
                  const dir = currentPath();
                  const sel = selectedName();

                  if (list.length === 0) {
                    return (
                      <View
                        style={{
                          paddingVertical: 52,
                          alignItems: "center",
                          justifyContent: "center",
                          gap: 8,
                        }}
                      >
                        <Text style={{ fontSize: 19, fontWeight: "600", color: hig.secondaryLabel }}>
                          {searchQuery().trim()
                            ? "No matching items"
                            : "This folder is empty"}
                        </Text>
                        <Text style={{ fontSize: 16, color: hig.tertiaryLabel }}>
                          {dir}
                        </Text>
                      </View>
                    );
                  }

                  return (
                    <View style={{ flexDirection: "column", gap: 3 }}>
                      {list.map((entry, idx) => {
                        const selected = sel === entry.name;
                        const vis = describeEntry(entry, dir, appBundles());
                        const rowBg = selected
                          ? hig.blue
                          : idx % 2 === 1
                            ? hig.zebraBg
                            : "transparent";
                        return (
                          <View
                            role="button"
                            onPress={(e: { clickCount?: number }) => onRowPress(entry, e)}
                            style={{
                              height: 36,
                              borderRadius: 7,
                              paddingHorizontal: 8,
                              backgroundColor: rowBg,
                              flexDirection: "row",
                              alignItems: "center",
                            }}
                            hoverStyle={selected ? undefined : { backgroundColor: hig.rowHover }}
                          >
                            {/* Icon badge + File Name */}
                            <View
                              style={{
                                flex: 1,
                                minWidth: 0,
                                overflow: "hidden",
                                flexDirection: "row",
                                alignItems: "center",
                                gap: 9,
                                paddingRight: 8,
                              }}
                            >
                              <View
                                style={{
                                  width: 38,
                                  height: 22,
                                  borderRadius: 5,
                                  backgroundColor: selected ? hig.onAccentPill : vis.fill,
                                  alignItems: "center",
                                  justifyContent: "center",
                                }}
                              >
                                <Text
                                  style={{
                                    fontSize: 10,
                                    fontWeight: "700",
                                    color: selected ? hig.onAccent : vis.color,
                                  }}
                                >
                                  {vis.badge}
                                </Text>
                              </View>
                              <Text
                                numberOfLines={1}
                                style={{
                                  fontSize: 13,
                                  fontWeight: selected || entry.kind === "dir" ? "600" : "400",
                                  color: selected ? hig.onAccent : hig.label,
                                }}
                              >
                                {entry.name}
                              </Text>
                            </View>

                            {/* Kind */}
                            {showKindCol ? (
                            <View style={{ width: 132 }}>
                              <Text
                                numberOfLines={1}
                                style={{
                                  fontSize: 12,
                                  color: selected ? hig.onAccentSub : hig.secondaryLabel,
                                }}
                              >
                                {vis.kindLabel}
                              </Text>
                            </View>
                            ) : null}

                            {/* Size */}
                            <View style={{ width: 74, alignItems: "flex-end" }}>
                              <Text
                                numberOfLines={1}
                                style={{
                                  fontSize: 12,
                                  color: selected ? hig.onAccentSub : hig.tertiaryLabel,
                                }}
                              >
                                {entry.kind === "dir" ? "--" : formatBytes(entry.size)}
                              </Text>
                            </View>
                          </View>
                        );
                      })}
                    </View>
                  );
                }}
              </Scroll>
            </View>
            ) : null}

            {/* ── Right Quick Look / Get Info Inspector Pane ── */}
            {() => {
              if (!showInspector()) return null;
              const dir = currentPath();
              const sel = selectedName();
              const entry = entries().find((e) => e.name === sel) ?? null;

              if (!entry) {
                const total = entries().length;
                const dirs = entries().filter((e) => e.kind === "dir").length;
                const files = total - dirs;
                return (
                  <View
                    style={{
                      width: fullWidthInspector ? undefined : inspectorW,
                      flex: fullWidthInspector ? 1 : undefined,
                      backgroundColor: hig.inspectorBg,
                      borderLeftWidth: fullWidthInspector ? 0 : 1,
                      borderLeftColor: hig.separator,
                      padding: 14,
                      flexDirection: "column",
                      gap: 12,
                    }}
                  >
                    <View style={{ alignItems: "center", paddingTop: 6, gap: 7 }}>
                      <View
                        style={{
                          width: 56,
                          height: 46,
                          borderRadius: 11,
                          backgroundColor: hig.folderFill,
                          borderWidth: 1,
                          borderColor: hig.folderBlue,
                          alignItems: "center",
                          justifyContent: "center",
                          boxShadow: "0 6 14 rgba(0, 0, 0, 0.25)",
                        }}
                      >
                        <Text style={{ fontSize: 16, fontWeight: "700", color: hig.folderBlue }}>
                          DIR
                        </Text>
                      </View>
                      <Text style={{ fontSize: 16, fontWeight: "700", color: hig.label }}>
                        {folderTitle(dir)}
                      </Text>
                      <Text style={{ fontSize: 12, color: hig.secondaryLabel }}>
                        {`${total} ${total === 1 ? "item" : "items"} · ${dirs} ${dirs === 1 ? "folder" : "folders"}, ${files} ${files === 1 ? "file" : "files"}`}
                      </Text>
                    </View>

                    <View
                      style={{
                        backgroundColor: hig.groupBg,
                        borderRadius: 10,
                        borderWidth: 1,
                        borderColor: hig.separator,
                        flexDirection: "column",
                      }}
                    >
                      <InspectorRow label="Kind" value="Folder" />
                      <InspectorRow label="Where" value={dir} />
                      <InspectorRow label="Filesystem" value="EwokOS VFS" last />
                    </View>

                    <Text
                      style={{
                        fontSize: 12,
                        color: hig.tertiaryLabel,
                        paddingHorizontal: 4,
                      }}
                    >
                      Select a file for live Quick Look preview, or double-click a folder to open it.
                    </Text>
                  </View>
                );
              }

              const vis = describeEntry(entry, dir, appBundles());
              const launchSpec = resolveLaunch(entry, dir);
              const full = joinPath(dir, entry.name);
              const pv = previewData();
              const pvLoading = previewLoading();

              return (
                <View
                  style={{
                    width: fullWidthInspector ? undefined : inspectorW,
                    flex: fullWidthInspector ? 1 : undefined,
                    backgroundColor: hig.inspectorBg,
                    borderLeftWidth: fullWidthInspector ? 0 : 1,
                    borderLeftColor: hig.separator,
                    padding: 14,
                    flexDirection: "column",
                    gap: 10,
                  }}
                >
                  {/* Hero Tile + Name */}
                  <View style={{ alignItems: "center", gap: 6, paddingTop: 2 }}>
                    <View
                      style={{
                        width: 54,
                        height: 44,
                        borderRadius: 11,
                        backgroundColor: vis.fill,
                        borderWidth: 1,
                        borderColor: vis.color,
                        alignItems: "center",
                        justifyContent: "center",
                        boxShadow: "0 6 14 rgba(0, 0, 0, 0.25)",
                      }}
                    >
                      <Text style={{ fontSize: 15, fontWeight: "700", color: vis.color }}>
                        {vis.badge}
                      </Text>
                    </View>
                    <Text numberOfLines={1} style={{ fontSize: 15, fontWeight: "700", color: hig.label }}>
                      {entry.name}
                    </Text>
                    <Text style={{ fontSize: 12, color: hig.secondaryLabel }}>
                      {entry.kind === "dir"
                        ? vis.kindLabel
                        : `${vis.kindLabel} · ${formatBytes(entry.size)}`}
                    </Text>
                  </View>

                  {/* Primary Actions */}
                  {launchSpec ? (
                    <View style={{ flexDirection: "column", gap: 6 }}>
                      <View
                        role="button"
                        onPress={() => launchApp(launchSpec)}
                        style={{
                          height: 32,
                          borderRadius: 7,
                          backgroundColor: hig.blue,
                          alignItems: "center",
                          justifyContent: "center",
                        }}
                        hoverStyle={{ backgroundColor: hig.blueHover }}
                        activeStyle={{ backgroundColor: hig.blueActive }}
                      >
                        <Text style={{ fontSize: 13, fontWeight: "600", color: hig.onAccent }}>
                          Open App
                        </Text>
                      </View>
                      {entry.kind === "dir" ? (
                        <View
                          role="button"
                          onPress={() => loadDir(full, true)}
                          style={{
                            height: 28,
                            borderRadius: 7,
                            backgroundColor: hig.controlBg,
                            borderWidth: 1,
                            borderColor: hig.separator,
                            alignItems: "center",
                            justifyContent: "center",
                          }}
                          hoverStyle={{ backgroundColor: hig.controlHover }}
                          activeStyle={{ backgroundColor: hig.controlActive }}
                        >
                          <Text style={{ fontSize: 12, fontWeight: "500", color: hig.label }}>
                            Browse Files
                          </Text>
                        </View>
                      ) : null}
                    </View>
                  ) : entry.kind === "dir" ? (
                    <View
                      role="button"
                      onPress={() => loadDir(full, true)}
                      style={{
                        height: 32,
                        borderRadius: 7,
                        backgroundColor: hig.blue,
                        alignItems: "center",
                        justifyContent: "center",
                      }}
                      hoverStyle={{ backgroundColor: hig.blueHover }}
                      activeStyle={{ backgroundColor: hig.blueActive }}
                    >
                      <Text style={{ fontSize: 13, fontWeight: "600", color: hig.onAccent }}>
                        Open Folder
                      </Text>
                    </View>
                  ) : null}

                  {/* Metadata Card */}
                  <View
                    style={{
                      backgroundColor: hig.groupBg,
                      borderRadius: 12,
                      borderWidth: 1,
                      borderColor: hig.separator,
                      flexDirection: "column",
                    }}
                  >
                    <InspectorRow label="Kind" value={vis.kindLabel} />
                    <InspectorRow
                      label="Size"
                      value={entry.kind === "dir" ? "--" : formatBytes(entry.size)}
                    />
                    <InspectorRow label="Mode" value={formatMode(entry.mode, entry.kind)} />
                    <InspectorRow label="Path" value={full} last />
                  </View>

                  {/* Quick Look Preview */}
                  {entry.kind === "file" ? (
                    <View style={{ flex: 1, flexDirection: "column", gap: 8 }}>
                      <View
                        style={{
                          flexDirection: "row",
                          justifyContent: "space-between",
                          alignItems: "center",
                          paddingHorizontal: 2,
                        }}
                      >
                        <Text
                          style={{
                            fontSize: 16,
                            fontWeight: "600",
                            color: hig.secondaryLabel,
                          }}
                        >
                          Quick Look
                        </Text>
                        {pv?.truncated ? (
                          <Text style={{ fontSize: 14, color: hig.orange }}>First 6 KB</Text>
                        ) : null}
                      </View>
                      <Scroll
                        scrollbar={false}
                        style={{
                          flex: 1,
                          backgroundColor: hig.fieldBg,
                          borderRadius: 10,
                          borderWidth: 1,
                          borderColor: hig.separator,
                          padding: 12,
                        }}
                      >
                        {pvLoading ? (
                          <Text style={{ fontSize: 15, color: hig.tertiaryLabel }}>
                            Loading preview...
                          </Text>
                        ) : !pv ? (
                          <Text style={{ fontSize: 15, color: hig.tertiaryLabel }}>
                            No preview available.
                          </Text>
                        ) : !pv.ok ? (
                          <Text style={{ fontSize: 15, color: hig.orange }}>
                            {pv.error ?? "Unable to preview file."}
                          </Text>
                        ) : pv.binary ? (
                          <View style={{ flexDirection: "column", gap: 8 }}>
                            <Text style={{ fontSize: 16, fontWeight: "600", color: hig.indigo }}>
                              {pv.hex?.startsWith("7f 45 4c 46")
                                ? "ELF Executable (aarch64)"
                                : "Binary Data"}
                            </Text>
                            <Text style={{ fontSize: 14, color: hig.secondaryLabel }}>
                              Header (48 bytes hex):
                            </Text>
                            <Text style={{ fontSize: 14, color: hig.label }}>
                              {pv.hex ?? ""}
                            </Text>
                          </View>
                        ) : (
                          <Text style={{ fontSize: 15, color: hig.label }}>
                            {pv.text && pv.text.length > 0 ? pv.text : "(empty file)"}
                          </Text>
                        )}
                      </Scroll>
                    </View>
                  ) : entry.kind !== "dir" ? (
                    <View
                      style={{
                        backgroundColor: hig.groupBg,
                        borderRadius: 10,
                        borderWidth: 1,
                        borderColor: hig.separator,
                        padding: 14,
                      }}
                    >
                      <Text style={{ fontSize: 15, color: hig.secondaryLabel }}>
                        EwokOS kernel VFS node ({entry.kind}). Direct read is skipped to avoid blocking device drivers.
                      </Text>
                    </View>
                  ) : null}
                </View>
              );
            }}
          </View>

          {/* ── Bottom Path Bar & Item Count Status Bar ── */}
          <View
            style={{
              height: 32,
              backgroundColor: hig.sidebarBg,
              borderTopWidth: 1,
              borderTopColor: hig.separator,
              paddingHorizontal: 12,
              flexDirection: "row",
              alignItems: "center",
              justifyContent: "space-between",
            }}
          >
            {/* Clickable Breadcrumbs */}
            <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
              {() => {
                const crumbs = breadcrumbs(currentPath());
                return crumbs.map((c, idx) => {
                  const isLast = idx === crumbs.length - 1;
                  return (
                    <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
                      {idx > 0 ? (
                        <Image
                          src={ICONS.chevronRight}
                          style={{ width: 11, height: 11, tintColor: hig.tertiaryLabel }}
                        />
                      ) : null}
                      <View
                        role="button"
                        onPress={() => {
                          if (!isLast) loadDir(c.path, true);
                        }}
                        style={{
                          paddingHorizontal: 6,
                          paddingVertical: 2,
                          borderRadius: 5,
                        }}
                        hoverStyle={isLast ? undefined : { backgroundColor: hig.rowHover }}
                      >
                        <Text
                          style={{
                            fontSize: 12,
                            fontWeight: isLast ? "600" : "400",
                            color: isLast ? hig.label : hig.secondaryLabel,
                          }}
                        >
                          {c.label}
                        </Text>
                      </View>
                    </View>
                  );
                });
              }}
            </View>

            {/* Right Status Summary */}
            <Text style={{ fontSize: 12, color: hig.secondaryLabel }}>
              {() => {
                const msg = launchStatus();
                if (msg) return msg;
                const total = entries().length;
                const shown = filteredAndSorted().length;
                const dirs = entries().filter((e) => e.kind === "dir").length;
                if (searchQuery().trim()) {
                  return `${shown} of ${total} items`;
                }
                return `${total} ${total === 1 ? "item" : "items"} · ${dirs} ${dirs === 1 ? "folder" : "folders"}`;
              }}
            </Text>
          </View>
        </View>
      </View>
        );
      }}
    </View>
  );
}

mount(() => (
  <Window id="main" transparent defaultSize={{ width: 860, height: 540 }}>
    {FinderApp}
  </Window>
));
