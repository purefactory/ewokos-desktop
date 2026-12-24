// EwokOS Native Terminal — pure-EwokOS NSH Terminal application.
//
// Uses `nsh/base`'s built-in VT100/ANSI `<Terminal>` component backed by
// `nsh/runtime/ewok_abi/term_bridge.c` (`/dev/term<pid>` vdevice + libewoksys
// `tty_*` line discipline + `/bin/shell`) with zero dependency on `xterm`.

import { cleanup, host, mount, signal, Text, View } from "nsh";
import { Terminal, type TerminalPalette, type TerminalRef } from "nsh/base";
import { Window } from "nsh/desktop";
import { createThemeStore, type ThemeTokens } from "./shared/theme";

interface TermTab {
  id: number;
  title: string;
  cwd: string;
  sid: number | null;
  pid: number | null;
  dev: string;
  cols: number;
  rows: number;
  status: "starting" | "running" | "exited" | "error";
  exitCode: number | null;
  error: string | null;
}

/** Approximate monospace column width (CJK / wide chars count as 2, ASCII as 1). */
function charColWidth(cp: number): number {
  if (
    (cp >= 0x1100 && cp <= 0x115f) ||
    (cp >= 0x2e80 && cp <= 0xa4cf) ||
    (cp >= 0xac00 && cp <= 0xd7a3) ||
    (cp >= 0xf900 && cp <= 0xfaff) ||
    (cp >= 0xfe10 && cp <= 0xfe6f) ||
    (cp >= 0xff00 && cp <= 0xff60) ||
    (cp >= 0xffe0 && cp <= 0xffe6) ||
    (cp >= 0x20000 && cp <= 0x3fffd)
  ) {
    return 2;
  }
  return 1;
}

function strColWidth(s: string): number {
  let w = 0;
  for (const ch of s) {
    w += charColWidth(ch.codePointAt(0) ?? 0);
  }
  return w;
}

/** Middle-truncate a string to <= maxCols columns (macOS NSLineBreakByTruncatingMiddle). */
function truncateStringMiddle(s: string, maxCols: number, ellipsis = "…"): string {
  const ellW = strColWidth(ellipsis);
  if (maxCols <= ellW) return ellipsis;
  if (strColWidth(s) <= maxCols) return s;
  const chars = Array.from(s);
  const target = maxCols - ellW;
  const leftBudget = Math.ceil(target / 2);
  const rightBudget = Math.floor(target / 2);

  let left = "";
  let lw = 0;
  for (let i = 0; i < chars.length; i++) {
    const cw = charColWidth(chars[i].codePointAt(0) ?? 0);
    if (lw + cw > leftBudget) break;
    left += chars[i];
    lw += cw;
  }

  let right = "";
  let rw = 0;
  for (let i = chars.length - 1; i >= 0; i--) {
    const cw = charColWidth(chars[i].codePointAt(0) ?? 0);
    if (rw + cw > rightBudget) break;
    right = chars[i] + right;
    rw += cw;
  }
  return `${left}${ellipsis}${right}`;
}

/**
 * macOS Terminal-standard middle path truncation:
 * - Returns the complete path unchanged when it fits in `maxCols`.
 * - Otherwise collapses intermediate path segments into `…` while preserving
 *   the root/home prefix (`/` or `~`) and the deepest trailing directory segments
 *   (plus the top-level anchor segment when space permits, e.g. `/usr/…/apps/terminal`).
 * - Falls back to middle-character truncation when a single directory name itself overflows.
 */
function truncatePathMiddle(fullPath: string, maxCols: number, ellipsis = "…"): string {
  if (strColWidth(fullPath) <= maxCols) return fullPath;
  if (maxCols <= strColWidth(ellipsis) + 2) return truncateStringMiddle(fullPath, maxCols, ellipsis);

  const isHome = fullPath === "~" || fullPath.startsWith("~/");
  const isAbs = fullPath.startsWith("/");
  if (!isHome && !isAbs) {
    return truncateStringMiddle(fullPath, maxCols, ellipsis);
  }

  const prefix = isHome ? "~/" : "/";
  const rest = isHome ? fullPath.slice(2) : fullPath.slice(1);
  const parts = rest.split("/").filter(Boolean);
  if (parts.length <= 1) {
    return truncateStringMiddle(fullPath, maxCols, ellipsis);
  }

  const leaf = parts[parts.length - 1];
  const minForm = `${prefix}${ellipsis}/${leaf}`;
  if (strColWidth(minForm) > maxCols) {
    const leadPrefix = `${prefix}${ellipsis}/`;
    const rem = maxCols - strColWidth(leadPrefix);
    if (rem >= strColWidth(ellipsis) + 4) {
      return `${leadPrefix}${truncateStringMiddle(leaf, rem, ellipsis)}`;
    }
    return truncateStringMiddle(fullPath, maxCols, ellipsis);
  }

  // Prefer true middle compression: keep the top-level anchor (`parts[0]`) +
  // deepest trailing segments whenever `<prefix><first>/<ellipsis>/<leaf>` fits.
  const anchoredBase = parts.length >= 3 ? `${prefix}${parts[0]}/${ellipsis}/` : null;
  if (anchoredBase && strColWidth(`${anchoredBase}${leaf}`) <= maxCols) {
    const tailParts: string[] = [leaf];
    for (let idx = parts.length - 2; idx >= 2; idx--) {
      const candidate = `${anchoredBase}${parts[idx]}/${tailParts.join("/")}`;
      if (strColWidth(candidate) <= maxCols) {
        tailParts.unshift(parts[idx]);
      } else {
        break;
      }
    }
    return `${anchoredBase}${tailParts.join("/")}`;
  }

  const tailParts: string[] = [leaf];
  for (let idx = parts.length - 2; idx >= 1; idx--) {
    const candidate = `${prefix}${ellipsis}/${parts[idx]}/${tailParts.join("/")}`;
    if (strColWidth(candidate) <= maxCols) {
      tailParts.unshift(parts[idx]);
    } else {
      break;
    }
  }
  return `${prefix}${ellipsis}/${tailParts.join("/")}`;
}

interface TabBarChrome {
  barBg: string;
  activeBg: string;
  hoverBg: string;
  activeEdge: string;
  divider: string;
  bottomBorder: string;
  closeHoverBg: string;
  addHoverBg: string;
  isPixel: boolean;
}

function tabBarChromeFor(tokens: ThemeTokens): TabBarChrome {
  if (tokens["--is-pixel"]) {
    return {
      barBg: "#020B05",
      activeBg: "#0B2814",
      hoverBg: "#061B0D",
      activeEdge: "#00FF4155",
      divider: "#00FF4133",
      bottomBorder: "#00FF4133",
      closeHoverBg: "#00FF4128",
      addHoverBg: "#00FF411E",
      isPixel: true,
    };
  }
  if (tokens["--is-light"]) {
    return {
      barBg: "#D8DAE0",
      activeBg: "#F1F2F6",
      hoverBg: "#CFD2DA",
      activeEdge: "#C2C5CE",
      divider: "#00000018",
      bottomBorder: "#C6C9D2",
      closeHoverBg: "#00000016",
      addHoverBg: "#00000010",
      isPixel: false,
    };
  }
  if (tokens["--is-glass"]) {
    return {
      barBg: "#070B1466",
      activeBg: "#FFFFFF1A",
      hoverBg: "#FFFFFF0D",
      activeEdge: "#FFFFFF24",
      divider: "#FFFFFF1A",
      bottomBorder: "#FFFFFF20",
      closeHoverBg: "#FFFFFF22",
      addHoverBg: "#FFFFFF16",
      isPixel: false,
    };
  }
  // Dark themes (macos-dark, midnight-ocean, emerald-noir)
  return {
    barBg: tokens["--bg-window"],
    activeBg: tokens["--bg-surface"],
    hoverBg: tokens["--bg-titlebar"],
    activeEdge: tokens["--border-control"],
    divider: tokens["--border-hairline"],
    bottomBorder: tokens["--border-hairline"],
    closeHoverBg: tokens["--bg-control-hover"],
    addHoverBg: tokens["--bg-hover"],
    isPixel: false,
  };
}

interface SpawnReply {
  ok?: boolean;
  sid?: number;
  pid?: number;
  dev?: string;
  cols?: number;
  rows?: number;
  error?: string;
}

interface TermDataEvent {
  sid?: number;
  data?: string;
}

interface TermExitEvent {
  sid?: number;
  code?: number;
}

function terminalPaletteFor(tokens: ThemeTokens): TerminalPalette {
  if (tokens["--is-pixel"]) {
    return {
      foreground: "#4DFF78",
      background: "#020804",
      ansi: [
        "#041409", "#1FD44E", "#39FF6A", "#80FF9E",
        "#14B844", "#2CE65D", "#66FF8C", "#B8FFC9",
        "#108A32", "#39FF6A", "#5CFF85", "#9EFFB5",
        "#2CE65D", "#4DFF78", "#80FF9E", "#E6FFEC",
      ],
    };
  }
  if (tokens["--is-light"]) {
    return {
      foreground: "#1E293B",
      background: "#FFFFFF",
      ansi: [
        "#1E293B", "#DC2626", "#16A34A", "#CA8A04",
        "#2563EB", "#9333EA", "#0891B2", "#64748B",
        "#475569", "#EF4444", "#22C55E", "#EAB308",
        "#3B82F6", "#A855F7", "#06B6D4", "#0F172A",
      ],
    };
  }
  if (tokens["--is-glass"]) {
    return {
      foreground: "#F1F5F9",
      background: "#090E1A00",
      ansi: [
        "#1E293B", "#FB7185", "#34D399", "#FBBF24",
        "#60A5FA", "#C084FC", "#22D3EE", "#E2E8F0",
        "#64748B", "#FDA4AF", "#6EE7B7", "#FDE68A",
        "#93C5FD", "#D8B4FE", "#67E8F9", "#FFFFFF",
      ],
    };
  }
  return {
    foreground: "#E6EDF3",
    background: tokens["--bg-stage"],
    ansi: [
      "#161B22", "#FF7B72", "#3FB950", "#D29922",
      "#58A6FF", "#BC8CFF", "#39C5CF", "#B1BAC4",
      "#6E7681", "#FFA198", "#56D364", "#E3B341",
      "#79C0FF", "#D2A8FF", "#56D4DD", "#F0F6FC",
    ],
  };
}

function TerminalApp() {
  const theme = createThemeStore({ syncBackdrop: true });

  let nextTabId = 1;
  const termRefs = new Map<number, TerminalRef>();
  const spawnedTabs = new Set<number>();
  const pendingOutput = new Map<number, string[]>();
  const promptCarry = new Map<number, string>();

  // Rewrite EwokOS `/bin/shell`'s raw prompt
  //   `\x1b[4m[/dev/term<pid>(:<user>)?]:<path>($|#)\x1b[0m `
  // into standard Apple macOS Terminal style (`ewok@EwokOS ~ % ` / `ewok@EwokOS themes % `),
  // while recording the full working directory path (`~` for home) for the session tab title.
  const EWOK_PROMPT_RE = /\x1b\[4m\[\/dev\/term\d+(?::([^\]]+))?\]:([^$#\x1b]+)([$#])\x1b\[0m /g;

  const formatAppleDir = (path: string, user: string): string => {
    const clean = path.length > 1 ? path.replace(/\/+$/, "") : path;
    if (clean === "/" || clean === "") return "/";
    if (clean === `/home/${user}` || clean === "/root") return "~";
    const slash = clean.lastIndexOf("/");
    return slash >= 0 ? clean.slice(slash + 1) || "/" : clean;
  };

  const formatFullPath = (path: string, user: string): string => {
    const clean = path.length > 1 ? path.replace(/\/+$/, "") : path;
    if (clean === "/" || clean === "") return "/";
    const home = `/home/${user}`;
    if (clean === home || clean === "/root") return "~";
    if (clean.startsWith(`${home}/`)) return `~${clean.slice(home.length)}`;
    if (clean.startsWith("/root/")) return `~${clean.slice(5)}`;
    return clean;
  };

  const formatAppleOutput = (tabId: number, raw: string): string => {
    const prev = promptCarry.get(tabId) ?? "";
    const text = prev + raw;
    promptCarry.delete(tabId);

    let lastPath: string | null = null;
    let out = text.replace(
      EWOK_PROMPT_RE,
      (_m, userPart: string | undefined, pathPart: string, markPart: string) => {
        const user = userPart && userPart.length > 0 ? userPart : markPart === "#" ? "root" : "ewok";
        const dir = formatAppleDir(pathPart, user);
        const fullPath = formatFullPath(pathPart, user);
        const sigil = markPart === "#" ? "#" : "%";
        lastPath = fullPath;
        return `${user}@EwokOS ${dir} ${sigil} `;
      },
    );

    // EwokOS's `/bin/clear` writes bare `\x1b[2J` without `\x1b[H`, relying on
    // legacy `gterminal` homing the cursor to `(0, 0)` on `CSI 2J`. Standard
    // VT100 (`nsh/base`) erases the screen without moving the cursor, leaving
    // the next prompt stranded on the old row. Normalize bare `\x1b[2J` to
    // `\x1b[2J\x1b[H` (idempotent when followed by `\x1b[H` or `\x1b[r;cH`).
    out = out.replace(/\x1b\[2J/g, "\x1b[2J\x1b[H");

    // If a chunk ended mid-prompt (`\x1b[4m[/dev/term...` without closing `\x1b[0m `),
    // hold only that small trailing fragment until the next chunk arrives.
    const partialIdx = out.lastIndexOf("\x1b[4m[/dev/term");
    if (partialIdx >= 0 && out.length - partialIdx < 160 && !out.slice(partialIdx).includes("\x1b[0m ")) {
      promptCarry.set(tabId, out.slice(partialIdx));
      out = out.slice(0, partialIdx);
    } else if (out.endsWith("\x1b[2")) {
      promptCarry.set(tabId, "\x1b[2");
      out = out.slice(0, -3);
    }

    if (lastPath !== null) {
      const cur = getTab(tabId);
      if (cur && (cur.cwd !== lastPath || cur.title !== lastPath)) {
        updateTab(tabId, { cwd: lastPath, title: lastPath });
      }
    }
    return out;
  };

  const writeTermOutput = (tabId: number, raw: string) => {
    const formatted = formatAppleOutput(tabId, raw);
    if (formatted) {
      termRefs.get(tabId)?.write(formatted);
    }
  };

  const makeTab = (id: number): TermTab => ({
    id,
    title: "/",
    cwd: "/",
    sid: null,
    pid: null,
    dev: "",
    cols: 80,
    rows: 24,
    status: "starting",
    exitCode: null,
    error: null,
  });

  const MAX_TABS = 6;
  const SLOTS = [0, 1, 2, 3, 4, 5] as const;

  const initialTab = makeTab(nextTabId++);
  // Each physical pane slot owns its own `signal<number | null>`, so adding,
  // closing, or switching tabs NEVER re-runs sibling slots or unmounts live
  // `<Terminal>` instances (preserving 100% of each session's screen & history).
  const slotTabIds = SLOTS.map((idx) =>
    signal<number | null>(idx === 0 ? initialTab.id : null),
  );
  const tabIds = signal<number[]>([initialTab.id]);
  const tabs = signal<TermTab[]>([initialTab]);
  const activeTabId = signal<number>(initialTab.id);
  const hoveredTabId = signal<number | null>(null);
  const hoveredCloseId = signal<number | null>(null);
  const tabStripWidth = signal<number>(830);
  const fontSize = signal<number>(13);
  const stageHeight = signal<number>(0);
  const bellFlash = signal<boolean>(false);
  // Keep terminal unfocused on initial launch so opening Terminal never pops up
  // the on-screen keyboard automatically; only carry focus across tab switches
  // after the user has explicitly interacted with the terminal pane.
  let userEngaged = false;

  const STAGE_PAD_TOP = 6;
  const STAGE_PAD_BOTTOM = 6;
  const STAGE_PAD_X = 10;

  // 1.35× vertical rhythm matches macOS Terminal's crisp line spacing (18px @ 13px).
  const lineHeight = () => Math.round(fontSize() * 1.35);
  // Snap `<Terminal>`'s box height to an exact multiple of `lineHeight()` so
  // `nsh/base`'s bottom-aligned row list has 0px leftover slack above row 0.
  const snappedTerminalHeight = () => {
    const avail = stageHeight() - STAGE_PAD_TOP - STAGE_PAD_BOTTOM;
    const lh = lineHeight();
    return avail >= lh ? Math.floor(avail / lh) * lh : 0;
  };
  const getTab = (id: number) => tabs().find((t) => t.id === id);
  const activeTab = () => getTab(activeTabId()) ?? tabs()[0];
  const tok = () => theme.tokens();

  const updateTab = (tabId: number, patch: Partial<TermTab>) => {
    tabs.set(tabs().map((t) => (t.id === tabId ? { ...t, ...patch } : t)));
  };

  const syncKeepAlive = () => {
    const anyLive = tabs().some((t) => t.status === "running" || t.status === "starting");
    void host.call("ewok.lifecycle.setKeepAlive", { active: anyLive }).catch(() => {});
  };

  const flushPendingOutput = (tabId: number, sid: number) => {
    const queued = pendingOutput.get(sid);
    const ref = termRefs.get(tabId);
    if (!queued || !ref) return;
    pendingOutput.delete(sid);
    for (const chunk of queued) {
      writeTermOutput(tabId, chunk);
    }
  };

  const spawnForTab = async (tabId: number, cols: number, rows: number) => {
    if (spawnedTabs.has(tabId)) return;
    spawnedTabs.add(tabId);
    const c = Math.max(20, Math.min(300, Math.floor(cols || 80)));
    const r = Math.max(6, Math.min(120, Math.floor(rows || 24)));
    updateTab(tabId, { status: "starting", cols: c, rows: r, error: null, exitCode: null });
    syncKeepAlive();

    try {
      const reply = (await host.call("ewok.term.spawn", {
        cols: c,
        rows: r,
        shell: "/bin/shell",
      })) as SpawnReply | null;

      if (reply?.ok && typeof reply.sid === "number" && reply.sid > 0) {
        const sid = reply.sid;
        if (!tabs().some((t) => t.id === tabId)) {
          void host.call("ewok.term.close", { sid }).catch(() => {});
          return;
        }
        updateTab(tabId, {
          sid,
          pid: typeof reply.pid === "number" ? reply.pid : null,
          dev: typeof reply.dev === "string" ? reply.dev : "",
          cols: typeof reply.cols === "number" ? reply.cols : c,
          rows: typeof reply.rows === "number" ? reply.rows : r,
          status: "running",
          error: null,
        });
        flushPendingOutput(tabId, sid);
        if (userEngaged && activeTabId() === tabId) {
          termRefs.get(tabId)?.focus();
        }
        syncKeepAlive();
      } else {
        const msg = reply?.error || "Failed to spawn /bin/shell";
        updateTab(tabId, { status: "error", error: msg });
        termRefs.get(tabId)?.write(`\r\n\x1b[31m[terminal] ${msg}\x1b[0m\r\n`);
        syncKeepAlive();
      }
    } catch (err) {
      const msg = String(err);
      updateTab(tabId, { status: "error", error: msg });
      termRefs.get(tabId)?.write(`\r\n\x1b[31m[terminal] ${msg}\x1b[0m\r\n`);
      syncKeepAlive();
    }
  };

  const scheduleFallbackSpawn = (tabId: number) => {
    setTimeout(() => {
      const cur = getTab(tabId);
      if (cur && !spawnedTabs.has(tabId)) {
        void spawnForTab(tabId, cur.cols, cur.rows);
      }
    }, 180);
  };
  scheduleFallbackSpawn(initialTab.id);

  // Incoming output & exit events from `term_bridge.c` via `nsh/runtime`.
  const offData = host.on("ewok.term.data", (raw: unknown) => {
    const ev = raw as TermDataEvent | null;
    if (!ev || typeof ev.sid !== "number" || typeof ev.data !== "string" || !ev.data) return;
    const owner = tabs().find((t) => t.sid === ev.sid);
    if (!owner) {
      const list = pendingOutput.get(ev.sid) ?? [];
      list.push(ev.data);
      pendingOutput.set(ev.sid, list);
      return;
    }
    writeTermOutput(owner.id, ev.data);
  });

  const offExit = host.on("ewok.term.exit", (raw: unknown) => {
    const ev = raw as TermExitEvent | null;
    if (!ev || typeof ev.sid !== "number") return;
    const owner = tabs().find((t) => t.sid === ev.sid);
    if (!owner) return;
    const code = typeof ev.code === "number" ? ev.code : 0;
    updateTab(owner.id, { status: "exited", exitCode: code });
    const msg =
      code === 0
        ? "\r\n\x1b[2m[Process completed]\x1b[0m\r\n"
        : `\r\n\x1b[2m[Process exited with status ${code}]\x1b[0m\r\n`;
    termRefs.get(owner.id)?.write(msg);
    syncKeepAlive();
  });

  const closeAllSessions = () => {
    for (const t of tabs()) {
      if (t.sid !== null) {
        void host.call("ewok.term.close", { sid: t.sid }).catch(() => {});
      }
    }
    void host.call("ewok.lifecycle.setKeepAlive", { active: false }).catch(() => {});
  };

  cleanup(() => {
    offData();
    offExit();
    closeAllSessions();
  });

  const restartTab = async (tabId: number) => {
    const cur = getTab(tabId);
    if (!cur) return;
    if (cur.sid !== null) {
      await host.call("ewok.term.close", { sid: cur.sid }).catch(() => {});
    }
    spawnedTabs.delete(cur.id);
    promptCarry.delete(cur.id);
    updateTab(cur.id, { sid: null, pid: null, status: "starting", exitCode: null, error: null });
    termRefs.get(cur.id)?.reset();
    await spawnForTab(cur.id, cur.cols, cur.rows);
  };

  const sendData = (tabId: number, data: string) => {
    userEngaged = true;
    const t = getTab(tabId);
    if (!t) return;
    if (t.status === "exited" || t.status === "error") {
      if (data === "\r") {
        void restartTab(tabId);
      }
      return;
    }
    if (t.sid === null || t.status !== "running") return;
    void host.call("ewok.term.write", { sid: t.sid, data }).catch(() => {});
  };

  const handleResize = (tabId: number, cols: number, rows: number) => {
    const c = Math.max(20, Math.min(300, Math.floor(cols)));
    const r = Math.max(6, Math.min(120, Math.floor(rows)));
    const cur = getTab(tabId);
    if (!cur) return;
    if (!spawnedTabs.has(tabId)) {
      void spawnForTab(tabId, c, r);
      return;
    }
    if (cur.cols === c && cur.rows === r) return;
    updateTab(tabId, { cols: c, rows: r });
    if (cur.sid !== null && cur.status === "running") {
      void host.call("ewok.term.resize", { sid: cur.sid, cols: c, rows: r }).catch(() => {});
    }
  };

  const selectTab = (tabId: number) => {
    activeTabId.set(tabId);
    if (userEngaged) {
      termRefs.get(tabId)?.focus();
      setTimeout(() => termRefs.get(tabId)?.focus(), 10);
    }
  };

  const addTab = () => {
    if (tabs().length >= MAX_TABS) return;
    const freeSlot = slotTabIds.find((s) => s() === null);
    if (!freeSlot) return;
    const nt = makeTab(nextTabId++);
    tabs.set([...tabs(), nt]);
    tabIds.set([...tabIds(), nt.id]);
    freeSlot.set(nt.id);
    activeTabId.set(nt.id);
    scheduleFallbackSpawn(nt.id);
  };

  const closeTab = (tabId: number) => {
    const list = tabs();
    const closedIdx = list.findIndex((t) => t.id === tabId);
    const target = closedIdx >= 0 ? list[closedIdx] : undefined;
    if (target?.sid !== null && target?.sid !== undefined) {
      void host.call("ewok.term.close", { sid: target.sid }).catch(() => {});
    }
    spawnedTabs.delete(tabId);
    promptCarry.delete(tabId);
    termRefs.delete(tabId);
    if (hoveredTabId() === tabId) hoveredTabId.set(null);
    if (hoveredCloseId() === tabId) hoveredCloseId.set(null);

    const ownerSlot = slotTabIds.find((s) => s() === tabId);
    const remaining = list.filter((t) => t.id !== tabId);
    if (remaining.length === 0) {
      const fresh = makeTab(nextTabId++);
      tabs.set([fresh]);
      tabIds.set([fresh.id]);
      if (ownerSlot) {
        ownerSlot.set(fresh.id);
      } else {
        slotTabIds[0].set(fresh.id);
      }
      activeTabId.set(fresh.id);
      scheduleFallbackSpawn(fresh.id);
    } else {
      if (ownerSlot) ownerSlot.set(null);
      tabs.set(remaining);
      tabIds.set(remaining.map((t) => t.id));
      if (activeTabId() === tabId) {
        const nextIdx = closedIdx >= 0 ? Math.min(closedIdx, remaining.length - 1) : remaining.length - 1;
        selectTab(remaining[nextIdx].id);
      }
    }
    syncKeepAlive();
  };

  const triggerBell = () => {
    bellFlash.set(true);
    setTimeout(() => bellFlash.set(false), 140);
  };

  const tabLabel = (id: number): string => {
    const cur = getTab(id);
    const fullPath = cur?.cwd || cur?.title || "/";
    const suffix = cur?.status === "exited" ? " — exited" : " — shell";
    const count = Math.max(1, tabIds().length);
    // Reserve horizontal chrome inside each tab: 12pt outer pad + 36pt close/spacer + 8pt title pad
    const availPx = Math.max(48, tabStripWidth() / count - 56);
    // 12pt SarasaMonoSC advances ~7.3pt per ASCII column (2 columns per CJK glyph)
    const maxCols = Math.max(6, Math.floor(availPx / 7.3));

    const suffixCols = strColWidth(suffix);
    if (strColWidth(fullPath) + suffixCols <= maxCols) {
      return `${fullPath}${suffix}`;
    }
    // macOS Terminal progressive priority:
    // 1) middle-truncate path while retaining ` — shell` if >= 12 cols remain for the path
    if (maxCols >= suffixCols + 12) {
      return `${truncatePathMiddle(fullPath, maxCols - suffixCols)}${suffix}`;
    }
    // 2) on very narrow tabs (4-6 open), drop ` — shell` so the path keeps maximum width
    return truncatePathMiddle(fullPath, maxCols);
  };

  const bar = () => tabBarChromeFor(tok());

  const TerminalPane = (props: { id: number }) => (
    <View
      style={
        snappedTerminalHeight() > 0
          ? { height: snappedTerminalHeight(), width: "100%" }
          : { flex: 1, width: "100%" }
      }
    >
      <Terminal
        ref={(r) => {
          termRefs.set(props.id, r);
          const cur = getTab(props.id);
          if (cur?.sid !== null && cur?.sid !== undefined) {
            flushPendingOutput(props.id, cur.sid);
          }
          if (userEngaged && activeTabId() === props.id) {
            r.focus();
          }
        }}
        fontSize={fontSize()}
        lineHeight={lineHeight()}
        scrollback={2000}
        cursorBlink={true}
        palette={terminalPaletteFor(tok())}
        accessibilityLabel="EwokOS Terminal"
        onData={({ data }) => sendData(props.id, data)}
        onResize={({ cols, rows }) => handleResize(props.id, cols, rows)}
        onTitleChange={({ title }) => {
          if (title) updateTab(props.id, { title });
        }}
        onBell={triggerBell}
        style={{ flex: 1 }}
      />
    </View>
  );

  const TabItem = (props: { id: number; index: number }) => {
    const id = props.id;
    const idx = props.index;
    const isActive = () => activeTabId() === id;
    const isHovered = () => hoveredTabId() === id;
    const isCloseHovered = () => hoveredCloseId() === id;
    const canClose = () => tabIds().length > 1;
    const showClose = () => canClose() && isHovered();
    const showInactiveDivider = () => {
      const list = tabIds();
      const activeId = activeTabId();
      return idx > 0 && activeId !== id && list[idx - 1] !== activeId;
    };
    const showActiveLeft = () => isActive() && idx > 0;
    const showActiveRight = () => isActive() && idx < tabIds().length - 1;

    return (
      <View
        onPress={() => selectTab(id)}
        onMouseEnter={() => hoveredTabId.set(id)}
        onMouseLeave={() => {
          if (hoveredTabId() === id) hoveredTabId.set(null);
          if (hoveredCloseId() === id) hoveredCloseId.set(null);
        }}
        style={{
          flex: 1,
          minWidth: 0,
          height: 27,
          position: "relative",
          flexDirection: "row",
          alignItems: "center",
          justifyContent: "space-between",
          paddingLeft: 6,
          paddingRight: 6,
          overflow: "hidden",
          backgroundColor: isActive()
            ? bar().activeBg
            : isHovered()
              ? bar().hoverBg
              : "transparent",
          borderLeftWidth: showActiveLeft() ? 1 : 0,
          borderLeftColor: bar().activeEdge,
          borderRightWidth: showActiveRight() ? 1 : 0,
          borderRightColor: bar().activeEdge,
        }}
      >
        {/* Subtle vertical hairline between adjacent inactive tabs */}
        <View
          style={{
            position: "absolute",
            left: 0,
            top: 6,
            width: 1,
            height: 15,
            backgroundColor: bar().divider,
            opacity: showInactiveDivider() ? 1 : 0,
            pointerEvents: "none",
          }}
        />

        {/* Left close button (macOS hover-reveal placement) */}
        <View
          style={{
            width: 18,
            height: 18,
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <View
            onPress={() => {
              if (canClose()) closeTab(id);
            }}
            onMouseEnter={() => {
              if (canClose()) hoveredCloseId.set(id);
            }}
            onMouseLeave={() => {
              if (hoveredCloseId() === id) hoveredCloseId.set(null);
            }}
            style={{
              width: 16,
              height: 16,
              borderRadius: bar().isPixel ? 0 : 4,
              alignItems: "center",
              justifyContent: "center",
              opacity: showClose() ? 1 : 0,
              pointerEvents: showClose() ? "auto" : "none",
              backgroundColor: isCloseHovered() ? bar().closeHoverBg : "transparent",
            }}
          >
            <Text
              style={{
                fontSize: 12,
                fontWeight: "500",
                color: isCloseHovered()
                  ? tok()["--text-primary"]
                  : tok()["--text-secondary"],
              }}
            >
              ×
            </Text>
          </View>
        </View>

        {/* Centered macOS tab title */}
        <View
          style={{
            flex: 1,
            minWidth: 0,
            alignItems: "center",
            justifyContent: "center",
            paddingLeft: 4,
            paddingRight: 4,
            overflow: "hidden",
          }}
        >
          <Text
            numberOfLines={1}
            style={{
              fontSize: 12,
              fontWeight: isActive() ? "500" : "400",
              color: isActive()
                ? tok()["--text-primary"]
                : tok()["--text-secondary"],
            }}
          >
            {tabLabel(id)}
          </Text>
        </View>

        {/* Right symmetry spacer so title stays dead-center */}
        <View style={{ width: 18, height: 18 }} />
      </View>
    );
  };

  return (
    <View
      style={{
        flex: 1,
        flexDirection: "column",
        backgroundColor: tok()["--bg-window"],
      }}
    >
      {/* macOS Terminal native flush full-width session tab bar */}
      <View
        style={{
          height: 28,
          flexDirection: "row",
          alignItems: "stretch",
          backgroundColor: bar().barBg,
          borderBottomWidth: 1,
          borderBottomColor: bar().bottomBorder,
        }}
      >
        <View
          onLayout={(e: { bounds?: { size?: { width?: number } } }) => {
            const w = Math.floor(e?.bounds?.size?.width ?? 0);
            if (w > 0 && w !== tabStripWidth()) {
              tabStripWidth.set(w);
            }
          }}
          style={{ flex: 1, flexDirection: "row", alignItems: "stretch" }}
        >
          {() =>
            tabIds().map((id, idx) => (
              <TabItem key={String(id)} id={id} index={idx} />
            ))
          }
        </View>

        {/* Flush right-edge New Tab (+) button */}
        <View
          onPress={addTab}
          hoverStyle={
            tabIds().length < MAX_TABS
              ? { backgroundColor: bar().addHoverBg }
              : undefined
          }
          style={{
            width: 30,
            height: 27,
            alignItems: "center",
            justifyContent: "center",
            borderLeftWidth: 1,
            borderLeftColor: bar().divider,
            backgroundColor: "transparent",
          }}
        >
          <Text
            style={{
              fontSize: 16,
              fontWeight: "400",
              color:
                tabIds().length < MAX_TABS
                  ? tok()["--text-secondary"]
                  : tok()["--text-disabled"],
            }}
          >
            +
          </Text>
        </View>
      </View>

      {/* Terminal Viewport — stacked fixed slots preserve 100% of every session's history */}
      <View
        onLayout={(e: { bounds?: { size?: { height?: number } } }) => {
          const h = Math.floor(e?.bounds?.size?.height ?? 0);
          if (h > 0 && h !== stageHeight()) {
            stageHeight.set(h);
          }
        }}
        style={{
          flex: 1,
          position: "relative",
          backgroundColor: bellFlash()
            ? tok()["--color-accent-soft"]
            : tok()["--is-light"]
              ? "#FFFFFF"
              : tok()["--bg-stage"],
        }}
      >
        {SLOTS.map((slotIdx) => (
          <View
            key={`slot-${slotIdx}`}
            style={{
              position: "absolute",
              top: 0,
              left: 0,
              right: 0,
              bottom: 0,
              flexDirection: "column",
              justifyContent: "flex-start",
              paddingLeft: STAGE_PAD_X,
              paddingRight: STAGE_PAD_X,
              paddingTop: STAGE_PAD_TOP,
              paddingBottom: STAGE_PAD_BOTTOM,
              opacity:
                slotTabIds[slotIdx]() !== null && slotTabIds[slotIdx]() === activeTabId()
                  ? 1
                  : 0,
              pointerEvents:
                slotTabIds[slotIdx]() !== null && slotTabIds[slotIdx]() === activeTabId()
                  ? "auto"
                  : "none",
            }}
          >
            {() => {
              const id = slotTabIds[slotIdx]();
              return id === null ? null : <TerminalPane id={id} />;
            }}
          </View>
        ))}
      </View>
    </View>
  );
}

mount(() => (
  <Window
    id="main"
    title="Terminal"
    transparent
    defaultSize={{ width: 860, height: 540 }}
    minSize={{ width: 360, height: 260 }}
  >
    {TerminalApp}
  </Window>
));
