import { useCallback, useEffect, useRef, useState } from "react";
import { api } from "./lib/host";
import type { Clip, Snapshot } from "./lib/contracts";
import { PHASES } from "./lib/format";
import { Editor } from "./pages/Editor";
import { Library } from "./pages/Library";
import { saveKey } from "./lib/library";
import { Replay } from "./pages/Replay";
import { SettingsPage, type Tab } from "./pages/Settings";
import { AddOnsPage } from "./pages/AddOns";
import { addonsNote, clearAddonsNote } from "./lib/addons";
import { firstStart, Welcome, type WelcomeFacts } from "./pages/Welcome";

const PAGES = ["Replay", "Library", "Add-ons", "Settings"] as const;
export type Page = (typeof PAGES)[number];

/** Reports a command's outcome in the message line at the bottom of the window. */
export type Run = (action: () => Promise<unknown>, done?: string) => Promise<boolean>;

export function App() {
  const [page, setPage] = useState<Page>("Replay");
  const [snapshot, setSnapshot] = useState<Snapshot>({ status: null, replaySeconds: 30, hotkeys: [] });
  const [clips, setClips] = useState<Clip[]>([]);
  // The clip being edited takes over the main area. `ask` holds where the user wanted to go while edits are unsaved.
  const [editing, setEditing] = useState<Clip | null>(null);
  const dirty = useRef(false); // a ref: the click handler must see the value the editor reported a moment ago
  const setDirty = useCallback((d: boolean) => void (dirty.current = d), []);
  const [ask, setAsk] = useState<(() => void) | null>(null);
  const settingsDirty = useRef(false);
  const setSettingsDirty = useCallback((d: boolean) => void (settingsDirty.current = d), []);
  const settingsSave = useRef<(() => Promise<boolean>) | null>(null);
  const [askSettings, setAskSettings] = useState<(() => void) | null>(null);
  // The status poll below is created once; it reaches the current `leave` through this.
  const leaveRef = useRef<(go: () => void) => void>(() => undefined);
  const [welcome, setWelcome] = useState<WelcomeFacts | null>(null);
  const [note, setNote] = useState(false);
  const mainRef = useRef<HTMLElement>(null);
  const [settingsTab, setSettingsTab] = useState<Tab>("Basics");
  const [message, setMessage] = useState<{ text: string; failed: boolean } | null>(null);
  // A clip to show in the Library as soon as it is listed.
  const [want, setWant] = useState<string | null>(null);
  const clearWant = useCallback(() => setWant(null), []);
  // The last request to show a clip that was handled; the first one seen was asked before this window.
  const asked = useRef<number | null>(null);
  // Studio opens on the Library when there are clips, unless a page was already picked.
  const placed = useRef(false);

  const refreshClips = useCallback(() => {
    api.clips().then(
      (list) => {
        setClips(list);
        if (!placed.current) {
          placed.current = true;
          if (list.some((clip) => !clip.trashed)) setPage("Library");
        }
      },
      (error) => setMessage({ text: String(error), failed: true }),
    );
  }, []);
  /** Every "open clip" ends here: the Library, with that clip chosen (null: nothing new chosen). */
  const show = useCallback((path: string | null) => {
    placed.current = true;
    setWant(path);
    setPage("Library");
    refreshClips();
  }, [refreshClips]);
  const refresh = useCallback(() => {
    api.status().then((next) => {
      setSnapshot(next);
      if (!next.status) return;
      const ask = next.status.show_clip ?? null;
      if (ask && asked.current !== null && ask.id !== asked.current) leaveRef.current(() => {
        closeEditor();
        show(ask.path);
      });
      asked.current = ask?.id ?? 0;
    }, () => setSnapshot((s) => ({ ...s, status: null })));
  }, [show]);

  // Started for a clip: the recorder's "Clip saved" message was clicked while Studio was closed.
  useEffect(() => {
    api.startClip().then((path) => path !== null && show(path), () => undefined);
  }, [show]);

  // Fresh install: sets the recommended quality once; the card shows once (one state value).
  useEffect(() => {
    firstStart().then((facts) => { if (facts) setWelcome(facts); }, (error) => setMessage({ text: String(error), failed: true }));
  }, []);

  // People who used Voice clipping before it became an add-on are told once.
  useEffect(() => {
    addonsNote().then((show) => { if (show) setNote(true); }, (error) => setMessage({ text: String(error), failed: true }));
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

  /** Leaving the editor or Settings with unsaved changes asks first. */
  const leave = (go: () => void) => {
    if (editing && dirty.current) setAsk(() => go);
    else if (!editing && page === "Settings" && settingsDirty.current) setAskSettings(() => go);
    else go();
  };
  leaveRef.current = leave;
  const closeEditor = () => {
    setEditing(null);
    setDirty(false);
    setAsk(null);
  };

  /** Both buttons of the note clear it for good; Open Add-ons also goes to the page. */
  const closeNote = (open: boolean) => {
    setNote(false);
    mainRef.current?.focus(); // the pressed button is gone
    clearAddonsNote().catch((error) => setMessage({ text: String(error), failed: true }));
    if (open) leave(() => { placed.current = true; closeEditor(); setPage("Add-ons"); setMessage(null); });
  };

  const phase = PHASES[snapshot.status?.phase ?? "Offline"];

  return (
    <div className="shell">
      <nav aria-label="Sections">
        <span className="brand">Naddle</span>
        {PAGES.map((name) => (
          <button key={name} aria-current={page === name ? "page" : undefined} onClick={() => {
              const go = () => {
                placed.current = true;
                closeEditor();
                if (name === "Settings" && name !== page) setSettingsTab("Basics");
                setPage(name);
                setMessage(null);
              };
              // The page already shown has nothing to leave, so its unsaved changes are not asked about.
              if (name === page && !editing) go();
              else leave(go);
            }}>
            {name}
          </button>
        ))}
        <span className={`state ${phase.tone}`}>{phase.title}</span>
      </nav>
      <main ref={mainRef} tabIndex={-1}>
        {askSettings && (
          <div className="leave" role="alertdialog" aria-label="Save your settings?" aria-describedby="leave-settings-text">
            <p id="leave-settings-text">Save your changes to the settings before you go?</p>
            <div className="actions">
              <button className="primary" onClick={async () => {
                const go = askSettings;
                setAskSettings(null);
                if (await settingsSave.current?.()) go();
              }}>Save</button>
              <button onClick={() => { const go = askSettings; setAskSettings(null); go(); }}>Discard</button>
              {/* Focus here scrolls the question into view: Settings is taller than the window. */}
              <button autoFocus onClick={() => setAskSettings(null)}>Stay</button>
            </div>
          </div>
        )}
        {editing && (
          <>
            {ask && (
              <div className="leave" role="alertdialog" aria-label="Leave without saving?" aria-describedby="leave-clip-text">
                <p id="leave-clip-text">Leave without saving? Your edits to this clip will be lost.</p>
                <div className="actions">
                  <button onClick={() => setAsk(null)}>Keep editing</button>
                  <button className="primary" onClick={() => ask()}>Leave</button>
                </div>
              </div>
            )}
            <Editor key={editing.path} clip={editing} run={run} onDirty={setDirty} onBack={() => leave(closeEditor)}
              onShow={(path) => leave(() => {
                closeEditor();
                show(path);
              })} />
          </>
        )}
        {!editing && page === "Replay" && welcome && (
          <Welcome facts={welcome} recording={["Buffering", "Saving"].includes(snapshot.status?.phase ?? "")}
            onChange={(tab) => { placed.current = true; setSettingsTab(tab); setPage("Settings"); setMessage(null); setWelcome(null); }} onDone={() => setWelcome(null)} />
        )}
        {!editing && page === "Replay" && note && (
          <section className="welcome" aria-label="Voice clipping moved">
            <p>Voice clipping is now an add-on. Install it to keep using it.</p>
            <div className="actions">
              <button type="button" className="primary" onClick={() => closeNote(true)}>Open Add-ons</button>
              <button type="button" onClick={() => closeNote(false)}>Not now</button>
            </div>
          </section>
        )}
        {!editing && page === "Replay" && <Replay snapshot={snapshot} clips={clips} run={run} show={show} />}
        {!editing && page === "Library" && <Library clips={clips} run={run} onEdit={setEditing} want={want} onWanted={clearWant} saveKey={saveKey(snapshot.hotkeys)} onShow={show} />}
        {!editing && page === "Add-ons" && <AddOnsPage run={run} voiceError={snapshot.status?.voice_clip_error ?? null} />}
        {!editing && page === "Settings" && <SettingsPage run={run} openAt={settingsTab} voiceClipError={snapshot.status?.voice_clip_error ?? null} onDirty={setSettingsDirty} saveRef={settingsSave} />}
      </main>
      <p className={`message${message?.failed ? " failed" : ""}`} role="status" aria-live="polite">
        {message?.text}
      </p>
    </div>
  );
}
