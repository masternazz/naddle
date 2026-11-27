import { useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Display, FocusPrivacy, Settings } from "../lib/contracts";
import { useConfig } from "./useConfig";
import { V2Import } from "./V2Import";

const GB = 1024 ** 3;

export function SettingsPage({ run }: { run: Run }) {
  const { draft, setDraft, reload, changed, discard, save } = useConfig(run);
  const [displays, setDisplays] = useState<Display[]>([]);
  useEffect(() => {
    api.displays().then(setDisplays, () => setDisplays([]));
  }, []);
  if (!draft) return <p className="empty">Loading settings…</p>;

  const settings = draft.defaults;
  const set = (edit: Partial<Settings>) => setDraft({ ...draft, defaults: { ...settings, ...edit } });
  const capture =
    typeof settings.capture === "string"
      ? settings.capture
      : "Display" in settings.capture
        ? settings.capture.Display
        : "window";

  return (
    <form className="form" onSubmit={(e) => { e.preventDefault(); save(); }}>
      <h1>Settings</h1>

      <fieldset>
        <legend>What to record</legend>
        <label>
          Source
          <select value={capture}
            onChange={(e) => set({ capture: e.target.value === "AutoGame" ? "AutoGame" : { Display: e.target.value } })}>
            <option value="AutoGame">Auto Game (full-screen and profiled apps)</option>
            {displays.map((display, index) => (
              <option key={display.id} value={display.id}>
                Screen {index + 1}: {display.width}×{display.height}{display.primary ? " (main)" : ""}
              </option>
            ))}
            {capture === "window" && <option value="window">A chosen window</option>}
          </select>
        </label>
        <label>
          When the game is not in front
          <select value={settings.focus_privacy}
            onChange={(e) => set({ focus_privacy: e.target.value as FocusPrivacy })}>
            <option value="MaskVideoKeepMic">Black picture, microphone only</option>
            <option value="PauseCapture">Pause everything</option>
            <option value="Continue">Keep recording the game</option>
          </select>
        </label>
      </fieldset>

      <fieldset>
        <legend>Replay and quality</legend>
        <label>
          Keep the last (seconds)
          <input type="number" min={5} max={1200} required value={settings.replay_seconds}
            onChange={(e) => set({ replay_seconds: Number(e.target.value) })} />
        </label>
        <label>
          Frames per second
          <select value={settings.frames_per_second}
            onChange={(e) => set({ frames_per_second: Number(e.target.value) })}>
            {[...new Set([30, 60, 120, settings.frames_per_second])].sort((a, b) => a - b).map((fps) => (
              <option key={fps}>{fps}</option>
            ))}
          </select>
        </label>
        <label>
          Quality (Mbps)
          <input type="number" min={1} max={150} required value={settings.bitrate_bits_per_second / 1_000_000}
            onChange={(e) => set({ bitrate_bits_per_second: Math.round(Number(e.target.value) * 1_000_000) })} />
        </label>
        <label>
          Encoder
          <select value={settings.encoder} onChange={(e) => set({ encoder: e.target.value as Settings["encoder"] })}>
            <option value="PreferHardware">Graphics card (recommended)</option>
            <option value="Cpu">Processor</option>
          </select>
        </label>
        <p className="note">
          About {Math.round((settings.bitrate_bits_per_second * settings.replay_seconds) / 8 / 1_000_000)} MB of memory
          for a full buffer.
        </p>
      </fieldset>

      <fieldset>
        <legend>Sound</legend>
        <label className="check">
          <input type="checkbox" checked={settings.system_audio}
            onChange={(e) => set({ system_audio: e.target.checked })} />
          Record what the computer plays
        </label>
        <label className="check">
          <input type="checkbox" checked={settings.microphone}
            onChange={(e) => set({ microphone: e.target.checked })} />
          Record the microphone
        </label>
      </fieldset>

      <fieldset>
        <legend>Storage</legend>
        <label>
          Clip folder (full path)
          <input required value={draft.clip_root} onChange={(e) => setDraft({ ...draft, clip_root: e.target.value })} />
        </label>
        <label>
          Pause recording below (GB free)
          <input type="number" min={0} step={0.5} required value={settings.reserve_bytes / GB}
            onChange={(e) => set({ reserve_bytes: Math.round(Number(e.target.value) * GB) })} />
        </label>
      </fieldset>

      <fieldset>
        <legend>Never record</legend>
        <label>
          Programs Auto Game ignores, one per line
          <textarea rows={3} placeholder="chat.exe" value={settings.excluded_executables.join("\n")}
            onChange={(e) => set({ excluded_executables: e.target.value.split("\n") })} />
        </label>
      </fieldset>

      <V2Import run={run} onChanged={reload} />

      <div className="savebar">
        <button type="submit" className="primary" disabled={!changed}>Save settings</button>
        <button type="button" disabled={!changed} onClick={discard}>Discard</button>
        <span className="note">Changing capture or quality restarts the buffer.</span>
      </div>
    </form>
  );
}
