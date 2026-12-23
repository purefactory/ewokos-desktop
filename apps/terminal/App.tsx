// EwokOS Native Terminal — pure-EwokOS NSH Terminal application.
//
// Uses `nsh/base`'s built-in VT100/ANSI `<Terminal>` component backed by
// `nsh/runtime/ewok_abi/term_bridge.c` (`/dev/term<pid>` vdevice + libewoksys
// `tty_*` line discipline + `/bin/shell`) with zero dependency on `xterm`.

import { cleanup, host, mount, signal, Text, View } from "nsh";
import { Terminal, type TerminalPalette, type TerminalRef } from "nsh/base";
import { Window } from "nsh/desktop";
import { createResponsive } from "./shared/responsive";
import { createThemeStore, type ThemeTokens } from "./shared/theme";

interface TermTab {
  id: number;
  title: string;
  sid: number | null;
  pid: number | null;
  dev: string;
  cols: number;
  rows: number;
  status: "starting" | "running" | "exited" | "error";
  exitCode: number | null;
  error: string | null;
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
  const resp = createResponsive();

  let nextTabId = 1;
  const termRefs = new Map<number, TerminalRef>();
  const spawnedTabs = new Set<number>();
  const pendingOutput = new Map<number, string[]>();
  const promptCarry = new Map<number, string>();

  // Rewrite EwokOS `/bin/shell`'s raw prompt
  //   `\x1b[4m[/dev/term<pid>(:<user>)?]:<path>($|#)\x1b[0m `
  // into standard Apple macOS Terminal (zsh `%n@%m %1~ %# `) style:
  //   `ewok@EwokOS / % `  /  `ewok@EwokOS apps % `  /  `ewok@EwokOS ~ % `
  const EWOK_PROMPT_RE = /\x1b\[4m\[\/dev\/term\d+(?::([^\]]+))?\]:([^$#\x1b]+)([$#])\x1b\[0m /g;

  const formatAppleDir = (path: string, user: string): string => {
    const clean = path.length > 1 ? path.replace(/\/+$/, "") : path;
    if (clean === "/" || clean === "") return "/";
    if (clean === `/home/${user}` || clean === "/root") return "~";
    const slash = clean.lastIndexOf("/");
    return slash >= 0 ? clean.slice(slash + 1) || "/" : clean;
  };

  const formatAppleOutput = (tabId: number, raw: string): string => {
    const prev = promptCarry.get(tabId) ?? "";
    const text = prev + raw;
    promptCarry.delete(tabId);

    let lastDir: string | null = null;
    let out = text.replace(
      EWOK_PROMPT_RE,
      (_m, userPart: string | undefined, pathPart: string, markPart: string) => {
        const user = userPart && userPart.length > 0 ? userPart : markPart === "#" ? "root" : "ewok";
        const dir = formatAppleDir(pathPart, user);
        const sigil = markPart === "#" ? "#" : "%";
        lastDir = dir;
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

    if (lastDir !== null) {
      const cur = getTab(tabId);
      if (cur && cur.title !== lastDir) {
        updateTab(tabId, { title: lastDir });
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
    title: "~",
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
  const fontSize = signal<number>(13);
  const stageHeight = signal<number>(0);
  const bellFlash = signal<boolean>(false);

  const STAGE_PAD_TOP = 4;
  const STAGE_PAD_BOTTOM = 4;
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
        if (activeTabId() === tabId) {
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
    termRefs
      .get(owner.id)
      ?.write(`\r\n\x1b[2m[Process exited with status ${code} — click Restart to start a new shell]\x1b[0m\r\n`);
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

  const sendData = (tabId: number, data: string) => {
    const t = getTab(tabId);
    if (!t || t.sid === null || t.status !== "running") return;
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
    termRefs.get(tabId)?.focus();
    setTimeout(() => termRefs.get(tabId)?.focus(), 10);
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
    const target = list.find((t) => t.id === tabId);
    if (target?.sid !== null && target?.sid !== undefined) {
      void host.call("ewok.term.close", { sid: target.sid }).catch(() => {});
    }
    spawnedTabs.delete(tabId);
    promptCarry.delete(tabId);
    termRefs.delete(tabId);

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
        const nextId = remaining[remaining.length - 1].id;
        selectTab(nextId);
      }
    }
    syncKeepAlive();
  };

  const restartActiveTab = async () => {
    const cur = activeTab();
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

  const clearActiveTab = () => {
    const cur = activeTab();
    if (!cur) return;
    const ref = termRefs.get(cur.id);
    if (!ref) return;
    ref.reset();
    if (cur.sid !== null && cur.status === "running") {
      void host.call("ewok.term.write", { sid: cur.sid, data: "\r" }).catch(() => {});
    }
    ref.focus();
  };

  const sendCtrlC = () => {
    const cur = activeTab();
    if (!cur) return;
    sendData(cur.id, "\x03");
    termRefs.get(cur.id)?.focus();
  };

  const bumpFontSize = (delta: number) => {
    const next = Math.max(10, Math.min(22, fontSize() + delta));
    fontSize.set(next);
    const cur = activeTab();
    if (cur) {
      setTimeout(() => termRefs.get(cur.id)?.focus(), 10);
    }
  };

  const triggerBell = () => {
    bellFlash.set(true);
    setTimeout(() => bellFlash.set(false), 140);
  };

  const windowTitle = () => {
    const cur = activeTab();
    if (!cur) return "Terminal";
    const base = cur.title && cur.title !== "shell" ? cur.title : "Terminal — /bin/shell";
    return `${base} (${cur.cols}×${cur.rows})`;
  };

  const isCompact = () => resp.isCompact();

  const statusText = () => {
    const cur = activeTab();
    if (!cur) return "Idle";
    if (cur.status === "running") {
      return cur.pid ? `/bin/shell · PID ${cur.pid}` : "/bin/shell";
    }
    if (cur.status === "starting") return "Starting /bin/shell…";
    if (cur.status === "exited") return `Exited (${cur.exitCode ?? 0})`;
    return cur.error ?? "Error";
  };

  const restartHighlighted = () =>
    activeTab()?.status === "exited" || activeTab()?.status === "error";

  const dotColorFor = (id: number) => {
    const st = getTab(id)?.status ?? "starting";
    if (st === "running") return tok()["--color-success"];
    if (st === "starting") return tok()["--color-warning"];
    return tok()["--color-danger"];
  };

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
          if (activeTabId() === props.id) {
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

  return (
    <View
      style={{
        flex: 1,
        flexDirection: "column",
        backgroundColor: tok()["--bg-window"],
      }}
    >
        {/* Top Tab & Action Bar — compact Apple macOS Terminal chrome */}
        <View
          style={{
            height: isCompact() ? 34 : 30,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
            paddingLeft: 10,
            paddingRight: 10,
            gap: 8,
            backgroundColor: tok()["--bg-titlebar"],
            borderBottomWidth: 1,
            borderBottomColor: tok()["--border-hairline"],
          }}
        >
          {/* Tab Strip */}
          <View style={{ flexDirection: "row", alignItems: "center", gap: 5, flex: 1 }}>
            {() =>
              tabIds().map((id) => (
                <View
                  key={String(id)}
                  onPress={() => selectTab(id)}
                  style={{
                    flexDirection: "row",
                    alignItems: "center",
                    gap: 6,
                    height: 22,
                    paddingLeft: 9,
                    paddingRight: tabIds().length > 1 ? 5 : 9,
                    borderRadius: 6,
                    backgroundColor:
                      activeTabId() === id ? tok()["--bg-control"] : "transparent",
                    borderWidth: 1,
                    borderColor:
                      activeTabId() === id ? tok()["--border-hairline"] : "transparent",
                  }}
                >
                  <View
                    style={{
                      width: 6,
                      height: 6,
                      borderRadius: 3,
                      backgroundColor: dotColorFor(id),
                    }}
                  />
                  <Text
                    style={{
                      fontSize: 12,
                      fontWeight: activeTabId() === id ? "600" : "400",
                      color:
                        activeTabId() === id
                          ? tok()["--text-primary"]
                          : tok()["--text-secondary"],
                    }}
                  >
                    {getTab(id)?.title || "shell"}
                  </Text>
                  {() =>
                    tabIds().length > 1 ? (
                      <View
                        onPress={() => closeTab(id)}
                        style={{
                          width: 16,
                          height: 16,
                          borderRadius: 4,
                          alignItems: "center",
                          justifyContent: "center",
                          backgroundColor: tok()["--bg-hover"],
                        }}
                      >
                        <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>×</Text>
                      </View>
                    ) : null
                  }
                </View>
              ))
            }

            {() =>
              tabIds().length < 6 ? (
                <View
                  onPress={addTab}
                  style={{
                    width: 22,
                    height: 22,
                    borderRadius: 6,
                    alignItems: "center",
                    justifyContent: "center",
                    backgroundColor: "transparent",
                  }}
                >
                  <Text
                    style={{
                      fontSize: 14,
                      fontWeight: "500",
                      color: tok()["--text-muted"],
                    }}
                  >
                    +
                  </Text>
                </View>
              ) : null
            }
          </View>

          {/* Right Utility Actions */}
          <View style={{ flexDirection: "row", alignItems: "center", gap: 4 }}>
            {() =>
              !isCompact() ? (
                <View style={{ flexDirection: "row", alignItems: "center", gap: 2 }}>
                  <View
                    onPress={() => bumpFontSize(-1)}
                    style={{
                      height: 22,
                      paddingLeft: 6,
                      paddingRight: 6,
                      borderRadius: 5,
                      alignItems: "center",
                      justifyContent: "center",
                      backgroundColor: "transparent",
                    }}
                  >
                    <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>A−</Text>
                  </View>
                  <View
                    onPress={() => bumpFontSize(1)}
                    style={{
                      height: 22,
                      paddingLeft: 6,
                      paddingRight: 6,
                      borderRadius: 5,
                      alignItems: "center",
                      justifyContent: "center",
                      backgroundColor: "transparent",
                    }}
                  >
                    <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>A+</Text>
                  </View>
                </View>
              ) : null
            }

            <View
              onPress={clearActiveTab}
              style={{
                height: 22,
                paddingLeft: 7,
                paddingRight: 7,
                borderRadius: 5,
                alignItems: "center",
                justifyContent: "center",
                backgroundColor: "transparent",
              }}
            >
              <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>Clear</Text>
            </View>

            <View
              onPress={() => void restartActiveTab()}
              style={{
                height: 22,
                paddingLeft: 7,
                paddingRight: 7,
                borderRadius: 5,
                alignItems: "center",
                justifyContent: "center",
                backgroundColor: restartHighlighted()
                  ? tok()["--color-accent"]
                  : "transparent",
              }}
            >
              <Text
                style={{
                  fontSize: 11,
                  fontWeight: restartHighlighted() ? "600" : "400",
                  color: restartHighlighted()
                    ? tok()["--text-on-accent"]
                    : tok()["--text-muted"],
                }}
              >
                Restart
              </Text>
            </View>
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

        {/* Compact Touch Helper Key Strip (mobile/compact viewports) */}
        {() =>
          isCompact() ? (
            <View
              style={{
                height: 36,
                flexDirection: "row",
                alignItems: "center",
                justifyContent: "space-around",
                paddingLeft: 8,
                paddingRight: 8,
                gap: 6,
                backgroundColor: tok()["--bg-sidebar"],
                borderTopWidth: 1,
                borderTopColor: tok()["--border-hairline"],
              }}
            >
              {[
                { label: "ESC", seq: "\x1b" },
                { label: "TAB", seq: "\t" },
                { label: "Ctrl+C", seq: "\x03" },
                { label: "↑", seq: "\x1b[A" },
                { label: "↓", seq: "\x1b[B" },
                { label: "↵", seq: "\r" },
              ].map((k) => (
                <View
                  key={k.label}
                  onPress={() => {
                    const cur = activeTab();
                    if (!cur) return;
                    sendData(cur.id, k.seq);
                    termRefs.get(cur.id)?.focus();
                  }}
                  style={{
                    flex: 1,
                    height: 26,
                    borderRadius: 6,
                    alignItems: "center",
                    justifyContent: "center",
                    backgroundColor: tok()["--bg-control"],
                  }}
                >
                  <Text
                    style={{
                      fontSize: 11,
                      fontWeight: "600",
                      color: tok()["--text-primary"],
                    }}
                  >
                    {k.label}
                  </Text>
                </View>
              ))}
            </View>
          ) : null
        }

        {/* Bottom Status Bar — whisper-quiet Apple footer */}
        <View
          style={{
            height: 22,
            flexDirection: "row",
            alignItems: "center",
            justifyContent: "space-between",
            paddingLeft: 10,
            paddingRight: 10,
            backgroundColor: tok()["--bg-titlebar"],
            borderTopWidth: 1,
            borderTopColor: tok()["--border-hairline"],
          }}
        >
          <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
            <Text style={{ fontSize: 11, color: tok()["--text-secondary"] }}>
              {statusText()}
            </Text>
            {() =>
              !isCompact() && Boolean(activeTab()?.dev) ? (
                <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>
                  {activeTab()?.dev ?? ""}
                </Text>
              ) : null
            }
          </View>

          <View style={{ flexDirection: "row", alignItems: "center", gap: 10 }}>
            <View
              onPress={sendCtrlC}
              style={{
                paddingLeft: 5,
                paddingRight: 5,
                borderRadius: 4,
              }}
            >
              <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>^C</Text>
            </View>
            <Text style={{ fontSize: 11, color: tok()["--text-muted"] }}>
              {activeTab() ? `${activeTab()!.cols}×${activeTab()!.rows} · ${fontSize()}px` : ""}
            </Text>
          </View>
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
