import { useEffect, useState } from "react";
import { api } from "../../lib/host";
import type { UpdateInfo } from "../../lib/contracts";

/**
 * The only place Naddle uses the network: Check for updates and Update now. The notes are shown
 * as plain text, never as HTML from the internet. Each text is one string, so UI Automation
 * (scripts/vm/update-test.ps1) reads it whole.
 */
export function Updates({ testVersions, onTestVersions }: {
  testVersions: boolean;
  onTestVersions: (on: boolean) => void;
}) {
  const [version, setVersion] = useState<string | null>(null);
  useEffect(() => {
    api.version().then(setVersion, () => setVersion(null));
  }, []);
  const [checking, setChecking] = useState(false);
  // "newest" after a check that found nothing newer.
  const [found, setFound] = useState<UpdateInfo | "newest" | null>(null);
  const [progress, setProgress] = useState<number | null>(null);
  const [error, setError] = useState<string | null>(null);

  const check = async () => {
    setChecking(true);
    setError(null);
    setFound(null);
    try {
      setFound((await api.checkUpdate(testVersions)) ?? "newest");
    } catch (failure) {
      setError(`Could not check: ${String(failure)}`);
    } finally {
      setChecking(false);
    }
  };
  const install = async (update: UpdateInfo) => {
    setError(null);
    setProgress(0);
    try {
      // On success Naddle closes, and the setup opens it again.
      await api.installUpdate(update.version, setProgress);
    } catch (failure) {
      setError(`Not updated: ${String(failure)}`);
      setProgress(null);
    }
  };

  return (
    <fieldset>
      <legend>Updates</legend>
      {version && <p>{`Naddle ${version}`}</p>}
      <label className="check">
        <input type="checkbox" checked={testVersions} onChange={(e) => onTestVersions(e.target.checked)} />
        Include test versions (alpha, beta)
      </label>
      <button type="button" disabled={checking || progress !== null} onClick={check}>
        {checking ? "Checking…" : "Check for updates"}
      </button>
      {found === "newest" && <p className="note" role="status">You have the newest version.</p>}
      {found && found !== "newest" && (
        <div className="update">
          <strong>{`Naddle ${found.version} is available.`}</strong>
          {found.notes && <pre>{found.notes}</pre>}
          <div className="actions">
            <button type="button" className="primary" disabled={progress !== null} onClick={() => install(found)}>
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
        </div>
      )}
      {error && <p className="taken" role="alert">{error}</p>}
      <p className="note">
        Naddle contacts GitHub only when you press Check for updates or Update now. The request says only which version
        of Naddle you have, and GitHub sees your IP address, as with any website.
      </p>
    </fieldset>
  );
}
