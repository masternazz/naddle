import type { Config, Corner, HotkeyAction, HotkeyBinding, OverlaySettings } from "../../lib/contracts";
import { VoiceClipSection } from "./VoiceClipSection";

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

export function KeysTab({ draft, setDraft, taken, voiceClipError, voiceInstalled }: {
  draft: Config;
  setDraft: (next: Config) => void;
  taken: string[];
  voiceClipError: string | null;
  voiceInstalled: boolean | null;
}) {
  return (
    <>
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

      {voiceInstalled === null ? null : voiceInstalled ? (
        <VoiceClipSection
          voiceClip={draft.voice_clip}
          error={voiceClipError}
          onChange={(voice_clip) => setDraft({ ...draft, voice_clip })}
        />
      ) : (
        <p className="note">Voice clipping is an add-on. Install it on the Add-ons page.</p>
      )}

      <Overlay overlay={draft.overlay} taken={taken} used={draft.hotkeys.map((binding) => binding.keys)} onChange={(overlay) => setDraft({ ...draft, overlay })} />
    </>
  );
}
