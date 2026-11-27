import { useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { V2State } from "../lib/contracts";

/** Offers V2's settings to V3. Nothing is written until the summary has been confirmed. */
export function V2Import({ run, onChanged }: { run: Run; onChanged: () => void }) {
  const [state, setState] = useState<V2State | null>(null);
  const [reviewing, setReviewing] = useState(false);
  const [reviewed, setReviewed] = useState(false);

  useEffect(() => {
    api.v2State().then(setState, (error) => run(() => Promise.reject(error)));
  }, [run]);

  const apply = async (action: () => Promise<unknown>, done: string) => {
    if (!(await run(action, done))) return;
    setReviewing(false);
    setReviewed(false);
    setState(await api.v2State());
    onChanged();
  };

  if (!state || (!state.found && !state.canUndo)) return null;
  const found = state.found;

  return (
    <fieldset>
      <legend>Naddle V2</legend>
      {found && !reviewing && (
        <>
          <p className="note">V2 settings were found on this PC. V2 and its files are left as they are.</p>
          <button type="button" onClick={() => setReviewing(true)}>Review import</button>
        </>
      )}
      {found && reviewing && (
        <>
          <dl className="summary">
            <dt>Clip folder</dt>
            <dd>{found.config.clip_root}</dd>
            <dt>Replay</dt>
            <dd>
              {found.config.defaults.replay_seconds} s at {found.config.defaults.frames_per_second} fps,{" "}
              {found.config.defaults.bitrate_bits_per_second / 1_000_000} Mbps
            </dd>
            <dt>Microphone</dt>
            <dd>{found.config.defaults.microphone ? "Recorded" : "Left out"}</dd>
            <dt>Profiles</dt>
            <dd>{found.config.profiles.map((p) => p.name).join(", ") || "None"}</dd>
          </dl>
          <ul className="note">
            {found.notes.map((note) => <li key={note}>{note}</li>)}
          </ul>
          <label className="check">
            <input type="checkbox" checked={reviewed} onChange={(e) => setReviewed(e.target.checked)} />
            Replace my V3 settings and profiles with these
          </label>
          <button type="button" className="primary" disabled={!reviewed}
            onClick={() => apply(api.v2Import, "V2 settings imported.")}>
            Import V2 settings
          </button>
          <button type="button" onClick={() => setReviewing(false)}>Cancel</button>
        </>
      )}
      {state.canUndo && !reviewing && (
        <button type="button" onClick={() => apply(api.v2Undo, "Your earlier settings are back.")}>
          Undo the import
        </button>
      )}
    </fieldset>
  );
}
