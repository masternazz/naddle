import { useState } from "react";
import type { Run } from "../../App";
import type { Config, Settings } from "../../lib/contracts";
import { V2Import } from "../V2Import";
import { Updates } from "./Updates";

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

export function AdvancedTab({ draft, setDraft, run, reload }: {
  draft: Config;
  setDraft: (next: Config) => void;
  run: Run;
  reload: () => void;
}) {
  const settings = draft.defaults;
  const set = (edit: Partial<Settings>) => setDraft({ ...draft, defaults: { ...settings, ...edit } });
  const setDelay = (index: number, delay_ms: number) =>
    set({ channels: settings.channels.map((c, at) => (at === index ? { ...c, delay_ms } : c)) });

  return (
    <>
      <fieldset>
        <legend>Encoder</legend>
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

      <Updates testVersions={draft.updates.test_versions}
        onTestVersions={(test_versions) => setDraft({ ...draft, updates: { ...draft.updates, test_versions } })} />

      <V2Import run={run} onChanged={reload} />
    </>
  );
}
