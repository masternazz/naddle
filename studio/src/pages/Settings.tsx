import { useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Display, FocusPrivacy, HotkeyAction, HotkeyBinding, Settings } from "../lib/contracts";
import { useConfig } from "./useConfig";
import { V2Import } from "./V2Import";

const GB = 1024 ** 3;

const NAMED_KEYS: Record<string, string> = {
  Insert: "Insert", Delete: "Delete", Home: "Home", End: "End", PageUp: "PageUp", PageDown: "PageDown",
  ArrowUp: "Up", ArrowDown: "Down", ArrowLeft: "Left", ArrowRight: "Right",
  Pause: "Pause", PrintScreen: "PrintScreen", ScrollLock: "ScrollLock",
  NumpadAdd: "NumpadAdd", NumpadSubtract: "NumpadSubtract", NumpadMultiply: "NumpadMultiply",
  NumpadDecimal: "NumpadDecimal", NumpadDivide: "NumpadDivide",
};

/** The chord text for a key press, or null for a modifier alone or a key Naddle cannot bind. */
function chordFrom(event: React.KeyboardEvent): string | null {
  const code = event.code;
  let key = NAMED_KEYS[code];
  const letter = /^Key([A-Z])$/.exec(code);
  const digit = /^(?:Digit|Numpad)([0-9])$/.exec(code);
  const fkey = /^F(\d{1,2})$/.exec(code);
  if (letter) key = letter[1];
  else if (digit) key = code.startsWith("Numpad") ? `Numpad${digit[1]}` : digit[1];
  else if (fkey && Number(fkey[1]) >= 1 && Number(fkey[1]) <= 24 && Number(fkey[1]) !== 12) key = `F${fkey[1]}`;
  if (!key) return null;
  const modifiers = [
    event.ctrlKey && "Ctrl",
    event.altKey && "Alt",
    event.shiftKey && "Shift",
    event.metaKey && "Win",
  ].filter(Boolean);
  return [...modifiers, key].join("+");
}

function HotkeyRow({ binding, taken, onChange, onRemove }: {
  binding: HotkeyBinding;
  taken: boolean;
  onChange: (next: HotkeyBinding) => void;
  onRemove: () => void;
}) {
  const kind = typeof binding.action === "string" ? binding.action : "SaveReplay";
  const seconds = typeof binding.action === "string" ? 30 : binding.action.SaveReplay.seconds;
  const setAction = (action: HotkeyAction) => onChange({ ...binding, action });
  return (
    <div className="hotkey-row">
      <select aria-label="Action" value={kind}
        onChange={(e) => setAction(e.target.value === "SaveReplay" ? { SaveReplay: { seconds } } : (e.target.value as "PauseResume" | "Marker"))}>
        <option value="SaveReplay">Save the last</option>
        <option value="PauseResume">Pause or resume</option>
        <option value="Marker">Add a marker</option>
      </select>
      {kind === "SaveReplay" ? (
        <input aria-label="Seconds" type="number" min={5} max={1200} required value={seconds}
          onChange={(e) => setAction({ SaveReplay: { seconds: Number(e.target.value) } })} />
      ) : <span className="note">&nbsp;</span>}
      <div>
        <input aria-label="Keys" readOnly placeholder="Press keys" value={binding.keys}
          onKeyDown={(e) => {
            const chord = chordFrom(e);
            if (!chord) return;
            e.preventDefault();
            onChange({ ...binding, keys: chord });
          }} />
        {taken && <span className="taken">In use by another program</span>}
      </div>
      <button type="button" onClick={onRemove}>Remove</button>
    </div>
  );
}

export function SettingsPage({ run }: { run: Run }) {
  const { draft, setDraft, reload, changed, discard, save } = useConfig(run);
  const [displays, setDisplays] = useState<Display[]>([]);
  const [taken, setTaken] = useState<string[]>([]);
  useEffect(() => {
    api.displays().then(setDisplays, () => setDisplays([]));
    api.status().then((snapshot) => setTaken(snapshot.status?.unavailable_hotkeys ?? []), () => setTaken([]));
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

      <fieldset>
        <legend>Hotkeys</legend>
        {draft.hotkeys.map((binding, index) => (
          <HotkeyRow key={index} binding={binding}
            taken={taken.some((chord) => chord.toLowerCase() === binding.keys.toLowerCase())}
            onChange={(next) => setDraft({ ...draft, hotkeys: draft.hotkeys.map((item, at) => (at === index ? next : item)) })}
            onRemove={() => setDraft({ ...draft, hotkeys: draft.hotkeys.filter((_, at) => at !== index) })} />
        ))}
        <button type="button" onClick={() => setDraft({ ...draft, hotkeys: [...draft.hotkeys, { keys: "", action: "Marker" }] })}>
          Add hotkey
        </button>
        <p className="note">Hotkeys work while the recorder runs. Windows keys and F12 are not available.</p>
      </fieldset>

      <V2Import run={run} onChanged={reload} />

      <div className="savebar">
        <button type="submit" className="primary" disabled={!changed || draft.hotkeys.some((binding) => !binding.keys)}>Save settings</button>
        <button type="button" disabled={!changed} onClick={discard}>Discard</button>
        <span className="note">Changing capture or quality restarts the buffer.</span>
      </div>
    </form>
  );
}
