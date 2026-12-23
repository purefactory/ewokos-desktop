// Shared EwokOS App State Preservation & Deep Background Hibernation SDK.
//
// Injected automatically across every NSH app via `./shared/state`.
// Apps wire `setupAppState({ capture, restore })` to preserve UI state across
// deep background process hibernation (~0 MB RAM while inactive, ~36 ms resume)
// and call `setBackgroundKeepAlive(true)` while performing active background
// work such as audio/video playback.

import { host } from "nsh";

export interface AppStateOptions<T> {
  /** Returns a compact JSON-serializable snapshot of the app's UI state. */
  capture: () => T;
  /** Re-applies a previously saved snapshot on resume. */
  restore: (state: T) => void;
}

/**
 * Connects an NSH app to the runtime's deep background hibernation protocol:
 * - Restores state synchronously from `ewok.state.restored` (before first paint)
 *   or asynchronously via `ewok.state.load` fallback.
 * - Captures latest state immediately when `ewok.lifecycle.willHibernate` fires.
 * - Returns `saveNow()` for optional proactive checkpointing.
 */
export function setupAppState<T>(opts: AppStateOptions<T>): () => void {
  let restoredOnce = false;
  const applyOnce = (raw: unknown) => {
    if (restoredOnce || raw == null || typeof raw !== "object") return;
    restoredOnce = true;
    try {
      opts.restore(raw as T);
    } catch {}
  };

  const saveNow = () => {
    if (!host.available()) return;
    try {
      const state = opts.capture();
      void host.call("ewok.state.save", { state }).catch(() => {});
    } catch {}
  };

  if (host.available()) {
    host.on("ewok.state.restored", (data) => {
      const st = (data as { state?: unknown } | null)?.state;
      applyOnce(st);
    });
    host.on("ewok.lifecycle.willHibernate", () => {
      saveNow();
    });
  }

  return saveNow;
}

/**
 * Tells the NSH runtime whether this app is currently executing active
 * background work (e.g. playing audio or video). While `true`, deep background
 * process hibernation is deferred so playback is never interrupted.
 */
export function setBackgroundKeepAlive(active: boolean): void {
  if (!host.available()) return;
  try {
    const p = host.call("ewok.lifecycle.setKeepAlive", { active });
    if (p && typeof p.catch === "function") {
      void p.catch(() => {});
    }
  } catch {}
}
