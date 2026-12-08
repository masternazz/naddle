import { useState } from "react";
import type { Run } from "../../App";
import { api } from "../../lib/host";
import { estimateMb } from "../../lib/channels";
import type { Config, Corner, Display, FocusPrivacy, HotkeyAction, HotkeyBinding, OverlaySettings, Settings } from "../../lib/contracts";
import { V2Import } from "../V2Import";
import { VoiceClipSection } from "./VoiceClipSection";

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

/** Takes the next keys pressed in it. */
function KeysInput({ label, keys, taken, onChange }: {
  label: string;
  keys: string;
  taken: string[];
  onChange: (keys: string) => void;
}) {
  return (
    <div>
      <input aria-label={label} readOnly placeholder="Press keys" value={keys}
        onKeyDown={(e) => {
          const chord = chordFrom(e);
          if (!chord) return;
          e.preventDefault();
          onChange(chord);
        }} />
      {taken.some((chord) => chord.toLowerCase() === keys.toLowerCase()) && <span className="taken">In use by another program</span>}
    </div>
  );
}

function HotkeyRow({ binding, taken, onChange, onRemove }: {
  binding: HotkeyBinding;
  taken: string[];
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
      <KeysInput label="Keys" keys={binding.keys} taken={taken} onChange={(keys) => onChange({ ...binding, keys })} />
      <button type="button" onClick={onRemove}>Remove</button>
    </div>
  );
}

/** Suggested when the panel is switched on: the first that no hotkey of Naddle uses. */
const PANEL_KEYS = ["Ctrl+Shift+F7", "Ctrl+Shift+F11", "Ctrl+Shift+F6", "Ctrl+Shift+F5", "Ctrl+Shift+F4"];

function panelKeys(used: string[]): string {
  const free = (keys: string) => !used.some((other) => other.toLowerCase() === keys.toLowerCase());
  return PANEL_KEYS.find(free) ?? PANEL_KEYS[0];
}

function Overlay({ overlay, taken, used, onChange }: {
  overlay: OverlaySettings;
  taken: string[];
  used: string[];
  onChange: (next: OverlaySettings) => void;
}) {
  const set = (edit: Partial<OverlaySettings>) => onChange({ ...overlay, ...edit });
  return (
    <fieldset>
      <legend>On-screen overlay</legend>
      <label className="check">
        <input type="checkbox" checked={overlay.enabled} onChange={(e) => set({ enabled: e.target.checked })} />
        Show Naddle on top of the game
      </label>
      <p className="note">
        Something small in one corner while a game is recorded. It has not been tested with any anti-cheat, and some
        are strict about any window on top of a game.
      </p>
      {overlay.enabled && (
        <>
          <label className="check">
            <input type="checkbox" checked={overlay.dot} onChange={(e) => set({ dot: e.target.checked })} />
            Show a dot: green is ready, red is recording
          </label>
          <label className="check">
            <input type="checkbox" checked={overlay.messages} onChange={(e) => set({ messages: e.target.checked })} />
            Show messages, such as "Clip saved"
          </label>
          <label>
            Corner
            <select value={overlay.corner} onChange={(e) => set({ corner: e.target.value as Corner })}>
              <option value="TopLeft">Top left</option>
              <option value="TopRight">Top right</option>
              <option value="BottomLeft">Bottom left</option>
              <option value="BottomRight">Bottom right</option>
            </select>
          </label>
          <label className="check">
            <input type="checkbox" checked={overlay.panel_hotkey !== null}
              onChange={(e) => set({ panel_hotkey: e.target.checked ? panelKeys(used) : null })} />
            Open a panel with a key, to save, record and change volumes
          </label>
          {overlay.panel_hotkey !== null && (
            <KeysInput label="Keys for the panel" keys={overlay.panel_hotkey} taken={taken}
              onChange={(panel_hotkey) => set({ panel_hotkey })} />
          )}
          <p className="note">
            You see it over games in a window or in borderless full screen, not over exclusive full screen. It is not in
            your clips, because Naddle records the game's own window. While you record a whole screen it stays hidden.
            A profile can switch it off for one game.
          </p>
        </>
      )}
    </fieldset>
  );
}

export function GeneralTab({ draft, setDraft, displays, taken, voiceClipError, run, reload }: {
  draft: Config;
  setDraft: (next: Config) => void;
  displays: Display[];
  taken: string[];
  voiceClipError: string | null;
  run: Run;
  reload: () => void;
}) {
  const [custom, setCustom] = useState(false);
  const [note, setNote] = useState<string | null>(null);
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
    <>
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
          <HotkeyRow key={index} binding={binding} taken={taken}
            onChange={(next) => setDraft({ ...draft, hotkeys: draft.hotkeys.map((item, at) => (at === index ? next : item)) })}
            onRemove={() => setDraft({ ...draft, hotkeys: draft.hotkeys.filter((_, at) => at !== index) })} />
        ))}
        <button type="button" onClick={() => setDraft({ ...draft, hotkeys: [...draft.hotkeys, { keys: "", action: { SaveReplay: { seconds: 30 } } }] })}>
          Add hotkey
        </button>
        <p className="note">Hotkeys work while the recorder runs. Windows keys and F12 are not available.</p>
      </fieldset>

      <VoiceClipSection
        voiceClip={draft.voice_clip}
        error={voiceClipError}
        onChange={(voice_clip) => setDraft({ ...draft, voice_clip })}
      />

      <Overlay overlay={draft.overlay} taken={taken} used={draft.hotkeys.map((binding) => binding.keys)} onChange={(overlay) => setDraft({ ...draft, overlay })} />

      <V2Import run={run} onChanged={reload} />
    </>
  );
}
