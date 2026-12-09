import { useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Clip, HotkeyAction, Snapshot } from "../lib/contracts";
import { Mixer } from "./Mixer";
import { canSave, clock, PHASES, size, when } from "../lib/format";

const describe = (action: HotkeyAction) =>
  action === "PauseResume" ? "pauses or resumes"
    : action === "Marker" ? "adds a marker"
      : action === "ToggleRecording" ? "starts or stops a long recording"
      : `saves ${clock(action.SaveReplay.seconds)}`;

const LENGTHS = [15, 30, 60, 120, 300];

interface Props {
  snapshot: Snapshot;
  clips: Clip[];
  run: Run;
  /** Opens a clip in the Library. */
  show: (path: string) => void;
}

export function Replay({ snapshot, clips, run, show }: Props) {
  const { status, replaySeconds, hotkeys } = snapshot;
  const phase = PHASES[status?.phase ?? "Offline"];
  const lengths = LENGTHS.filter((s) => s < replaySeconds).concat(replaySeconds);
  const [chosen, setChosen] = useState(30);
  const length = Math.min(chosen, replaySeconds);
  const recent = clips.filter((clip) => !clip.trashed).slice(0, 4);
  const paused = status?.paused ?? false;
  const held = status?.buffered_seconds ?? 0;
  const recording = status?.recording_seconds ?? null;
  const share = (seconds: number) => `${(100 * Math.min(seconds, replaySeconds)) / replaySeconds}%`;

  return (
    <div className="replay">
      <section className={`deck ${phase.tone}`} aria-labelledby="state-title">
        <h1 id="state-title">{phase.title}</h1>
        <p>{status?.detail ?? phase.help}</p>
        {status?.active_profile && <p className="note">Profile: {status.active_profile}</p>}

        {/* The tape: the whole buffer, with the part a save would take marked. */}
        <div className="tape" role="img"
          aria-label={`${clock(held)} of ${clock(replaySeconds)} buffered; a save takes the last ${clock(Math.min(length, held))}`}>
          <div className="held" style={{ width: share(held) }} />
          {held > 0 && <div className="take" style={{ width: share(Math.min(length, held)) }} />}
        </div>
        <div className="scale" aria-hidden="true">
          <span>-{clock(replaySeconds)}</span>
          <span>-{clock(replaySeconds / 2)}</span>
          <span>now</span>
        </div>

        <fieldset className="lengths">
          <legend>Clip length</legend>
          {lengths.map((seconds) => (
            <label key={seconds}>
              <input type="radio" name="length" checked={length === seconds} onChange={() => setChosen(seconds)} />
              <span>{clock(seconds)}</span>
            </label>
          ))}
        </fieldset>

        <div className="actions">
          {status ? (
            <>
              <button
                className="primary"
                disabled={!canSave(status.phase, status.buffered_seconds)}
                onClick={() => run(() => api.saveReplay(length), `Saved the last ${clock(length)}.`)}
              >
                Save replay
              </button>
              <button
                disabled={recording === null && !["Buffering", "PrivacyMasking"].includes(status.phase)}
                onClick={() => run(() => (recording === null ? api.startRecording() : api.stopRecording()),
                  recording === null ? "Recording started." : "Recording saved.")}
              >
                {recording === null ? "Start recording" : `Stop recording (${clock(recording)})`}
              </button>
              <button onClick={() => run(() => api.setPaused(!paused && status.phase !== "Faulted"))}>
                {paused ? "Resume capture" : status.phase === "Faulted" ? "Try again" : "Pause capture"}
              </button>
            </>
          ) : (
            <button className="primary" onClick={() => run(() => api.startRecorder())}>
              Start recorder
            </button>
          )}
        </div>
        {status && <p className="note" aria-live="off">{clock(held)} of {clock(replaySeconds)} buffered.</p>}
        {hotkeys.length > 0 && (
          <p className="note">In a game: {hotkeys.map(({ keys, action }) => `${keys} ${describe(action)}`).join(", ")}.</p>
        )}
        {!hotkeys.some(({ action }) => action === "ToggleRecording") && (
          <p className="note">Set a key for long recordings in Settings.</p>
        )}
        <Mixer status={status} run={run} />
      </section>

      <aside>
        <section aria-labelledby="recent-title">
          <h2 id="recent-title">Recent clips</h2>
          {recent.length === 0 && <p className="note">Saved replays appear here.</p>}
          <ul className="recent">
            {recent.map((clip) => (
              <li key={clip.path}>
                <button onClick={() => show(clip.path)}>
                  <strong>{clip.name}</strong>
                  <span>
                    {when(clip.modifiedMs)} · {size(clip.bytes)}
                  </span>
                </button>
              </li>
            ))}
          </ul>
        </section>
        {status && (
          <section aria-labelledby="health-title">
            <h2 id="health-title">Health</h2>
            <dl>
              <dt>Source</dt>
              <dd>{status.capture_mode === "AutoGame" ? "Auto Game" : status.capture_mode}</dd>
              <dt>Sound</dt>
              <dd>{status.channels.filter((c) => c.record).map((c) => c.name).join(", ") || "None"}</dd>
              <dt>Free space</dt>
              <dd>{status.storage.free_bytes === null ? "Unknown" : size(status.storage.free_bytes)}</dd>
            </dl>
          </section>
        )}
      </aside>
    </div>
  );
}
