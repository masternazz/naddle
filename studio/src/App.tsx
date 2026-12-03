import { useCallback, useEffect, useState } from "react";
import { api } from "./lib/host";
import type { Clip, Snapshot } from "./lib/contracts";
import { PHASES } from "./lib/format";
import { Library } from "./pages/Library";
import { Profiles } from "./pages/Profiles";
import { Replay } from "./pages/Replay";
import { SettingsPage } from "./pages/Settings";

const PAGES = ["Replay", "Library", "Profiles", "Settings"] as const;
export type Page = (typeof PAGES)[number];

/** Reports a command's outcome in the message line at the bottom of the window. */
export type Run = (action: () => Promise<unknown>, done?: string) => Promise<boolean>;

export function App() {
  const [page, setPage] = useState<Page>("Replay");
  const [snapshot, setSnapshot] = useState<Snapshot>({ status: null, replaySeconds: 30, hotkeys: [] });
  const [clips, setClips] = useState<Clip[]>([]);
  const [message, setMessage] = useState<{ text: string; failed: boolean } | null>(null);

  const refresh = useCallback(() => {
    api.status().then(setSnapshot, () => setSnapshot((s) => ({ ...s, status: null })));
  }, []);
  const refreshClips = useCallback(() => {
    api.clips().then(setClips, (error) => setMessage({ text: String(error), failed: true }));
  }, []);

  useEffect(() => {
    let status: ReturnType<typeof setInterval> | undefined;
    let files: ReturnType<typeof setInterval> | undefined;
    const stop = () => {
      clearInterval(status);
      clearInterval(files);
      status = files = undefined;
    };
    // Polling stops while the window is hidden and catches up at once when it is shown.
    const start = () => {
      stop();
      if (document.visibilityState !== "visible") return;
      refresh();
      refreshClips();
      status = setInterval(refresh, 750);
      // Clips saved with a hotkey appear without being asked for.
      files = setInterval(refreshClips, 5_000);
    };
    start();
    document.addEventListener("visibilitychange", start);
    return () => {
      document.removeEventListener("visibilitychange", start);
      stop();
    };
  }, [refresh, refreshClips]);

  const run: Run = useCallback(
    async (action, done) => {
      try {
        await action();
        setMessage(done ? { text: done, failed: false } : null);
        return true;
      } catch (error) {
        setMessage({ text: String(error), failed: true });
        return false;
      } finally {
        refresh();
        refreshClips();
      }
    },
    [refresh, refreshClips],
  );

  const phase = PHASES[snapshot.status?.phase ?? "Offline"];

  return (
    <div className="shell">
      <nav aria-label="Sections">
        <span className="brand">Naddle</span>
        {PAGES.map((name) => (
          <button key={name} aria-current={page === name ? "page" : undefined} onClick={() => {
              setPage(name);
              setMessage(null);
            }}>
            {name}
          </button>
        ))}
        <span className={`state ${phase.tone}`}>{phase.title}</span>
      </nav>
      <main>
        {page === "Replay" && <Replay snapshot={snapshot} clips={clips} run={run} open={setPage} />}
        {page === "Library" && <Library clips={clips} run={run} />}
        {page === "Profiles" && <Profiles run={run} />}
        {page === "Settings" && <SettingsPage run={run} />}
      </main>
      <p className={`message${message?.failed ? " failed" : ""}`} role="status" aria-live="polite">
        {message?.text}
      </p>
    </div>
  );
}
