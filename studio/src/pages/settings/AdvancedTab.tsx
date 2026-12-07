import { useEffect, useRef, useState } from "react";
import { api } from "../../lib/host";
import { START_LIMIT_GB, changeAutostart, micChoice, overLimit, probablyCleaned } from "../../lib/advanced";
import type { AudioDevice, Config, Settings, VoiceSettings } from "../../lib/contracts";
import { size } from "../../lib/format";

/** Keeps what is typed as it is until the field is left, so a minus sign can come before its number. */
export function DelayInput({ value, onChange }: { value: number; onChange: (ms: number) => void }) {
  const [typed, setTyped] = useState<string | null>(null);
  return (
    <input type="number" min={-500} max={500} step={10} value={typed ?? value}
      onChange={(e) => {
        setTyped(e.target.value);
        // Empty while there is only a minus sign.
        if (e.target.value !== "") onChange(Math.max(-500, Math.min(500, Math.round(Number(e.target.value)))));
      }}
      onBlur={() => setTyped(null)} />
  );
}

export function AdvancedTab({ draft, setDraft, devices }: {
  draft: Config;
  setDraft: (next: Config) => void;
  devices: AudioDevice[] | null;
}) {
  const settings = draft.defaults;
  const set = (edit: Partial<Settings>) => setDraft({ ...draft, defaults: { ...settings, ...edit } });
  const setVoice = (edit: Partial<VoiceSettings>) => set({ voice: { ...settings.voice, ...edit } });
  const voice = settings.voice;
  // The wait for a measurement is long; the result goes into whatever the draft is by then.
  const latest = useRef(draft);
  latest.current = draft;

  const mic = micChoice(settings);
  const micName = mic.kind === "device" && mic.id !== null ? devices?.find((d) => d.id === mic.id)?.name : undefined;
  const [count, setCount] = useState<number | null>(null);
  const [measured, setMeasured] = useState<string | null>(null);
  const measure = async () => {
    if (mic.kind !== "device" || count !== null) return;
    setMeasured(null);
    setCount(3);
    const tick = setInterval(() => setCount((n) => (n && n > 1 ? n - 1 : n)), 1000);
    try {
      const level = Math.round(await api.measureNoise(mic.id, voice));
      const now = latest.current;
      setDraft({ ...now, defaults: { ...now.defaults, voice: { ...now.defaults.voice, gate: true, gate_open_db: level } } });
      setMeasured(`Done. The silence-when-quiet switch is now on and opens at ${level} dB. Save to keep it.`);
    } catch (error) {
      setMeasured(`Could not measure: ${String(error)}`);
    } finally {
      clearInterval(tick);
      setCount(null);
    }
  };

  const setDelay = (index: number, delay_ms: number) =>
    set({ channels: settings.channels.map((c, at) => (at === index ? { ...c, delay_ms } : c)) });

  const [used, setUsed] = useState<number | null>(null);
  useEffect(() => {
    api.clips().then((clips) => setUsed(clips.filter((c) => !c.trashed).reduce((sum, c) => sum + c.bytes, 0)), () => setUsed(null));
  }, []);
  const limit = draft.storage_limit_gb;
  const warning = used === null ? null : overLimit(used, limit);

  // Applied at once, not part of the draft.
  const [autostart, setAutostart] = useState<boolean | null>(null);
  const [autostartError, setAutostartError] = useState<string | null>(null);
  useEffect(() => {
    api.getAutostart().then(setAutostart, (error) => setAutostartError(`Could not check this: ${String(error)}`));
  }, []);
  const toggleAutostart = async (on: boolean) => {
    setAutostart(on);
    const result = await changeAutostart(api.setAutostart, on);
    setAutostart(result.on);
    setAutostartError(result.error);
  };

  return (
    <>
      <fieldset>
        <legend>Microphone</legend>
        <label className="check">
          <input type="checkbox" checked={voice.noise_suppression}
            onChange={(e) => setVoice({ noise_suppression: e.target.checked })} />
          Remove background noise
        </label>
        <p className="note">Noise suppression. Leave this off if Sonar, NVIDIA Broadcast, Krisp or similar already cleans this microphone.</p>
        {probablyCleaned(micName) && <p className="note">{micName} looks like it is already cleaned, so this may do it twice.</p>}
        <label className="check">
          <input type="checkbox" checked={voice.gate} onChange={(e) => setVoice({ gate: e.target.checked })} />
          Silence the mic when I am not talking
        </label>
        <p className="note">Noise gate. It opens above the noise floor of your room.</p>
        {voice.gate && (
          <label>
            Opens at {voice.gate_open_db} dB
            <input type="range" min={-80} max={-10} value={voice.gate_open_db}
              onChange={(e) => setVoice({ gate_open_db: Number(e.target.value) })} />
          </label>
        )}
        {mic.kind === "none" ? (
          <p className="note">There is no microphone channel to measure. Mark one as your microphone on the Sound tab.</p>
        ) : (
          <>
            <button type="button" disabled={count !== null} onClick={measure}>
              {count === null ? "Measure my room" : `Stay quiet… ${count}`}
            </button>
            {measured && <p className="note" role="status">{measured}</p>}
          </>
        )}
        <label>
          Microphone volume: {voice.gain_db > 0 ? "+" : ""}{voice.gain_db} dB
          <input type="range" min={-20} max={30} value={voice.gain_db}
            onChange={(e) => setVoice({ gain_db: Number(e.target.value) })} />
        </label>
      </fieldset>

      <fieldset>
        <legend>Sync</legend>
        {settings.channels.length === 0 ? (
          <p className="note">Delays need your own channels. Choose them on the Sound tab.</p>
        ) : (
          <>
            {settings.channels.map((c, index) => (
              <label key={index}>
                {c.name} (ms)
                <DelayInput value={c.delay_ms} onChange={(ms) => setDelay(index, ms)} />
              </label>
            ))}
            <p className="note">A positive number moves that sound later. A negative one moves it earlier.</p>
          </>
        )}
      </fieldset>

      <fieldset>
        <legend>Recording</legend>
        <label className="check">
          <input type="checkbox" checked={settings.show_cursor} onChange={(e) => set({ show_cursor: e.target.checked })} />
          Show the mouse cursor
        </label>
        <label>
          Bitrate
          <select value={settings.rate_control} onChange={(e) => set({ rate_control: e.target.value as Settings["rate_control"] })}>
            <option value="Variable">Variable: smaller files</option>
            <option value="Steady">Steady: same amount every second</option>
          </select>
        </label>
        <label>
          Keyframe every
          <select value={settings.keyframe_seconds} onChange={(e) => set({ keyframe_seconds: Number(e.target.value) })}>
            <option value={1}>1 second</option>
            <option value={2}>2 seconds</option>
            <option value={4}>4 seconds</option>
          </select>
        </label>
        <p className="note">Shorter means quick cuts land closer to the point you pick, at slightly lower quality for the same size.</p>
      </fieldset>

      <fieldset>
        <legend>Storage</legend>
        <label className="check">
          <input type="checkbox" checked={limit !== null}
            onChange={(e) => setDraft({ ...draft, storage_limit_gb: e.target.checked ? START_LIMIT_GB : null })} />
          Limit the space clips use
        </label>
        {limit !== null && (
          <label>
            Limit (GB)
            <input type="number" min={5} max={100000} required value={limit}
              onChange={(e) => setDraft({ ...draft, storage_limit_gb: Number(e.target.value) })} />
          </label>
        )}
        <p className="note">
          The oldest clips that are not favorites go to the Windows Recycle Bin. When the bin is full, Windows removes the oldest things in it for good.
          {used !== null && ` Your clips use ${size(used)} now.`}
        </p>
        {warning && <p className="taken" role="alert">{warning}</p>}
      </fieldset>

      <fieldset>
        <legend>Updates</legend>
        <label className="check">
          <input type="checkbox" checked={draft.updates.check}
            onChange={(e) => setDraft({ ...draft, updates: { ...draft.updates, check: e.target.checked } })} />
          Check for updates
        </label>
        <label className="check">
          <input type="checkbox" checked={draft.updates.test_versions} disabled={!draft.updates.check}
            onChange={(e) => setDraft({ ...draft, updates: { ...draft.updates, test_versions: e.target.checked } })} />
          Include test versions (alpha, beta)
        </label>
        <p className="note">
          Once a day Naddle asks GitHub for its list of releases. The request says only which version of Naddle you
          have, and GitHub sees your IP address, as with any website. Nothing is installed until you click Update now.
        </p>
      </fieldset>

      <fieldset>
        <legend>Windows</legend>
        <label className="check">
          <input type="checkbox" checked={autostart === true} disabled={autostart === null}
            onChange={(e) => toggleAutostart(e.target.checked)} />
          Start with Windows
        </label>
        <p className="note">Applies at once. It is not part of Save.</p>
        {autostartError && <p className="taken" role="alert">{autostartError}</p>}
      </fieldset>
    </>
  );
}
