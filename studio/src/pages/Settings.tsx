import { useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { AudioDevice, Display, FocusPrivacy, HotkeyAction, HotkeyBinding, Settings } from "../lib/contracts";
import { DeviceSelect } from "./DeviceSelect";
import { useConfig } from "./useConfig";
import { V2Import } from "./V2Import";

const GB = 1024 ** 3;

type Preset = "Low" | "Medium" | "High" | "Native";
const PRESET_NAMES: Preset[] = ["Low", "Medium", "High", "Native"];
const PRESETS: Record<Preset, Pick<Settings, "output_height" | "frames_per_second" | "bitrate_bits_per_second">> = {
  Low: { output_height: 720, frames_per_second: 30, bitrate_bits_per_second: 5_000_000 },
  Medium: { output_height: 1080, frames_per_second: 60, bitrate_bits_per_second: 12_000_000 },
  High: { output_height: 1440, frames_per_second: 60, bitrate_bits_per_second: 20_000_000 },
  Native: { output_height: null, frames_per_second: 60, bitrate_bits_per_second: 30_000_000 },
};

/** The preset whose values these are, or "Custom". */
function presetOf(settings: Settings): Preset | "Custom" {
  return PRESET_NAMES.find((name) => {
    const preset = PRESETS[name];
    return preset.output_height === settings.output_height
      && preset.frames_per_second === settings.frames_per_second
      && preset.bitrate_bits_per_second === settings.bitrate_bits_per_second;
  }) ?? "Custom";
}

/** Size of a full replay in MB: video plus 192 kbit/s per audio track. Mirrors naddle-core. */
function estimateMb(settings: Settings): number {
  // Separate audio splits what plays into game and voice chat; several sources also get a mix.
  const played = settings.system_audio ? (settings.separate_audio ? 2 : 1) : 0;
  const sources = played + Number(settings.microphone);
  const tracks = sources > 1 ? sources + 1 : sources;
  const bitsPerSecond = settings.bitrate_bits_per_second + tracks * 192_000;
  return Math.round((bitsPerSecond * settings.replay_seconds) / 8 / 1_000_000);
}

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
        onChange={(e) => setAction(e.target.value === "SaveReplay" ? { SaveReplay: { seconds } } : (e.target.value as "PauseResume" | "Marker" | "ToggleRecording"))}>
        <option value="SaveReplay">Save the last</option>
        <option value="PauseResume">Pause or resume</option>
        <option value="Marker">Add a marker</option>
        <option value="ToggleRecording">Start or stop recording</option>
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
  const [devices, setDevices] = useState<AudioDevice[] | null>(null);
  const [taken, setTaken] = useState<string[]>([]);
  const [custom, setCustom] = useState(false);
  const [note, setNote] = useState<string | null>(null);
  useEffect(() => {
    api.displays().then(setDisplays, () => setDisplays([]));
    // On failure the list stays unknown, so saved devices are not marked as unplugged.
    api.audioDevices().then(setDevices, () => undefined);
    api.status().then((snapshot) => setTaken(snapshot.status?.unavailable_hotkeys ?? []), () => setTaken([]));
  }, []);
  if (!draft) return <p className="empty">Loading settings…</p>;

  const settings = draft.defaults;
  const set = (edit: Partial<Settings>) => setDraft({ ...draft, defaults: { ...settings, ...edit } });
  const shownPreset = custom ? "Custom" : presetOf(settings);
  const choosePreset = (name: string) => {
    if (name === "Custom") {
      setCustom(true);
      return;
    }
    setCustom(false);
    set(PRESETS[name as Preset]);
  };
  const recommend = async () => {
    try {
      const name = (await api.recommendedQuality()) as Preset;
      setCustom(false);
      set(PRESETS[name]);
      setNote(`Set to ${name} for this PC.`);
    } catch (error) {
      setNote(`Could not check this PC: ${String(error)}`);
    }
  };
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
        <p className="note">About {estimateMb(settings)} MB for a full replay.</p>
        <label>
          Keep it in
          <select value={settings.buffer} onChange={(e) => set({ buffer: e.target.value as Settings["buffer"] })}>
            <option value="Auto">Automatic: memory, or disk when it is large</option>
            <option value="Memory">Memory</option>
            <option value="Disk">Disk</option>
          </select>
        </label>
        <label>
          Quality preset
          <select value={shownPreset} onChange={(e) => choosePreset(e.target.value)}>
            <option value="Low">Low: 720p, 30 fps, 5 Mbps</option>
            <option value="Medium">Medium: 1080p, 60 fps, 12 Mbps</option>
            <option value="High">High: 1440p, 60 fps, 20 Mbps</option>
            <option value="Native">Native: screen size, 60 fps, 30 Mbps</option>
            <option value="Custom">Custom</option>
          </select>
        </label>
        <button type="button" onClick={recommend}>Recommended for this PC</button>
        {note && <p className="note">{note}</p>}
        {shownPreset === "Custom" && (
          <>
            <label>
              Height
              <select value={settings.output_height ?? ""}
                onChange={(e) => set({ output_height: e.target.value === "" ? null : Number(e.target.value) })}>
                <option value="">Native (screen size)</option>
                <option value="1440">1440p</option>
                <option value="1080">1080p</option>
                <option value="720">720p</option>
                <option value="480">480p</option>
              </select>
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
          </>
        )}
        <label>
          Encoder
          <select value={settings.encoder} onChange={(e) => set({ encoder: e.target.value as Settings["encoder"] })}>
            <option value="PreferHardware">Graphics card (recommended)</option>
            <option value="Cpu">Processor</option>
          </select>
        </label>
        <label>
          Video format
          <select value={settings.codec} disabled={settings.encoder === "Cpu"}
            onChange={(e) => set({ codec: e.target.value as Settings["codec"] })}>
            <option value="H264">H.264: plays everywhere</option>
            <option value="Hevc">HEVC: sharper at the same size, but some apps cannot play it</option>
          </select>
        </label>
        {settings.codec === "Hevc" && settings.encoder !== "Cpu" && (
          <p className="note">If the PC crashes while you record a session in HEVC, that recording is lost. H.264 keeps it.</p>
        )}
        {settings.encoder === "Cpu" && <p className="note">The processor makes only H.264.</p>}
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
        <label className="check">
          <input type="checkbox" checked={draft.save_sound}
            onChange={(e) => setDraft({ ...draft, save_sound: e.target.checked })} />
          Play a sound when a clip is saved
        </label>
        <p className="note">The sound is picked up by the system sound recording, so it can appear at the start of the next clip.</p>
        <DeviceSelect label="Microphone" devices={devices} input={true} value={settings.microphone_device}
          onChange={(next) => set({ microphone_device: next })} />
        <DeviceSelect label="Speakers or headphones" devices={devices} input={false} value={settings.output_device}
          onChange={(next) => set({ output_device: next })} />
        <label className="check">
          <input type="checkbox" checked={settings.separate_audio}
            onChange={(e) => set({ separate_audio: e.target.checked })} />
          Separate tracks for game, voice chat and microphone
        </label>
        <p className="note">
          With separate tracks, other programs, such as music, are left out while a game is recorded.
          Needs Windows 10 build 20348 or Windows 11.
        </p>
        {settings.separate_audio && (
          <label>
            Voice chat programs, one per line
            <textarea rows={4} placeholder="Discord.exe" value={settings.voice_programs.join("\n")}
              onChange={(e) => set({ voice_programs: e.target.value.split("\n") })} />
          </label>
        )}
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
        <button type="button" onClick={() => setDraft({ ...draft, hotkeys: [...draft.hotkeys, { keys: "", action: { SaveReplay: { seconds: 30 } } }] })}>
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
