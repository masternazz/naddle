import { useEffect, useState } from "react";
import { api } from "../lib/host";
import type { UpdateInfo } from "../lib/contracts";

const DAY = 24 * 60 * 60 * 1000;

/** Looks for a newer Naddle when the window opens, then once a day while it stays open. */
export function useUpdate(): UpdateInfo | null {
  const [update, setUpdate] = useState<UpdateInfo | null>(null);
  useEffect(() => {
    // A failed look stays quiet; the next one may work.
    const look = () => api.checkUpdate().then(setUpdate, () => undefined);
    look();
    const timer = setInterval(look, DAY);
    return () => clearInterval(timer);
  }, []);
  return update;
}

/** The new version, its notes as plain text (never as HTML from the internet), and Update now. */
export function UpdateBar({ update }: { update: UpdateInfo }) {
  const [progress, setProgress] = useState<number | null>(null);
  const [error, setError] = useState<string | null>(null);
  const install = async () => {
    setError(null);
    setProgress(0);
    try {
      // On success Naddle closes, and the setup opens it again.
      await api.installUpdate(update.version, setProgress);
    } catch (failure) {
      setError(String(failure));
      setProgress(null);
    }
  };
  return (
    <section className="update" aria-label="Update">
      {/* One text each, so UI Automation (scripts/vm/update-test.ps1) reads them whole. */}
      <strong>{`Naddle ${update.version} is available.`}</strong>
      {update.notes && (
        <details>
          <summary>What is new</summary>
          <pre>{update.notes}</pre>
        </details>
      )}
      <div className="actions">
        <button type="button" className="primary" disabled={progress !== null} onClick={install}>
          {progress === null ? "Update now" : "Downloading…"}
        </button>
        {progress !== null && (
          <>
            <progress max={1} value={progress} aria-label="Download" />
            <span className="note">{`${Math.round(progress * 100)}%`}</span>
          </>
        )}
      </div>
      <p className="note">
        Naddle closes while the new version is installed, then opens again. The replay it holds now is not kept.
      </p>
      {error && <p className="taken" role="alert">{`Not updated: ${error}`}</p>}
    </section>
  );
}
