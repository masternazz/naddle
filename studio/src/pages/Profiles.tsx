import type { Run } from "../App";
import type { Overrides, Profile } from "../lib/contracts";
import { useConfig } from "./useConfig";

const INHERIT: Overrides = {
  replay_seconds: null,
  frames_per_second: null,
  bitrate_bits_per_second: null,
  microphone: null,
  system_audio: null,
  output_height: null,
  hide_overlay: false,
};

const heightShown = (height: Overrides["output_height"]) =>
  height === null ? "" : height === "Native" ? "native" : String(height.Height);
const heightFrom = (value: string): Overrides["output_height"] =>
  value === "" ? null : value === "native" ? "Native" : { Height: Number(value) };

export function Profiles({ run }: { run: Run }) {
  const { draft, setDraft, changed, discard, save } = useConfig(run);
  if (!draft) return <p className="empty">Loading profiles…</p>;
  const profiles = draft.profiles;
  const update = (next: Profile[]) => setDraft({ ...draft, profiles: next });
  const edit = (index: number, change: Partial<Profile>) =>
    update(profiles.map((profile, i) => (i === index ? { ...profile, ...change } : profile)));
  const defaults = draft.defaults;

  return (
    <form className="form" onSubmit={(e) => { e.preventDefault(); save(); }}>
      <h1>Profiles</h1>
      <p className="note">
        A profile gives one program its own settings, and lets Auto Game record it even in a window. Empty fields use
        your normal settings.
      </p>

      {profiles.map((profile, index) => {
        const program = "FileName" in profile.matcher ? profile.matcher.FileName : profile.matcher.ExactPath;
        const set = (o: Partial<Overrides>) => edit(index, { overrides: { ...profile.overrides, ...o } });
        const number = (value: string) => (value === "" ? null : Number(value));
        const choice = (value: string) => (value === "" ? null : value === "on");
        const shown = (value: boolean | null) => (value === null ? "" : value ? "on" : "off");
        return (
          <fieldset key={index}>
            <legend>{profile.name || "New profile"}</legend>
            <label>
              Name
              <input required value={profile.name} onChange={(e) => edit(index, { name: e.target.value })} />
            </label>
            <label>
              Program (file name or full path)
              <input required placeholder="game.exe" value={program}
                onChange={(e) => {
                  const value = e.target.value;
                  edit(index, { matcher: /[\\/]/.test(value) ? { ExactPath: value } : { FileName: value } });
                }} />
            </label>
            <label>
              Keep the last (seconds)
              <input type="number" min={5} max={1200} placeholder={String(defaults.replay_seconds)}
                value={profile.overrides.replay_seconds ?? ""}
                onChange={(e) => set({ replay_seconds: number(e.target.value) })} />
            </label>
            <label>
              Frames per second
              <input type="number" min={1} max={240} placeholder={String(defaults.frames_per_second)}
                value={profile.overrides.frames_per_second ?? ""}
                onChange={(e) => set({ frames_per_second: number(e.target.value) })} />
            </label>
            <label>
              Quality (Mbps)
              <input type="number" min={1} max={150}
                placeholder={String(defaults.bitrate_bits_per_second / 1_000_000)}
                value={profile.overrides.bitrate_bits_per_second === null
                  ? "" : profile.overrides.bitrate_bits_per_second / 1_000_000}
                onChange={(e) => {
                  const mbps = number(e.target.value);
                  set({ bitrate_bits_per_second: mbps === null ? null : Math.round(mbps * 1_000_000) });
                }} />
            </label>
            <label>
              Height
              <select value={heightShown(profile.overrides.output_height)}
                onChange={(e) => set({ output_height: heightFrom(e.target.value) })}>
                <option value="">Normal setting</option>
                <option value="native">Native (screen size)</option>
                <option value="1440">1440p</option>
                <option value="1080">1080p</option>
                <option value="720">720p</option>
                <option value="480">480p</option>
              </select>
            </label>
            <label>
              Computer sound
              <select value={shown(profile.overrides.system_audio)}
                onChange={(e) => set({ system_audio: choice(e.target.value) })}>
                <option value="">Normal setting</option>
                <option value="on">Record</option>
                <option value="off">Leave out</option>
              </select>
            </label>
            <label>
              Microphone
              <select value={shown(profile.overrides.microphone)}
                onChange={(e) => set({ microphone: choice(e.target.value) })}>
                <option value="">Normal setting</option>
                <option value="on">Record</option>
                <option value="off">Leave out</option>
              </select>
            </label>
            {draft.overlay.enabled && (
              <label className="check">
                <input type="checkbox" checked={!profile.overrides.hide_overlay}
                  onChange={(e) => set({ hide_overlay: !e.target.checked })} />
                Show the on-screen overlay
              </label>
            )}
            <button type="button" onClick={() => update(profiles.filter((_, i) => i !== index))}>
              Remove profile
            </button>
          </fieldset>
        );
      })}

      <button type="button"
        onClick={() => update([...profiles, { name: "", matcher: { FileName: "" }, overrides: INHERIT }])}>
        Add profile
      </button>
      <div className="savebar">
        <button type="submit" className="primary" disabled={!changed}>Save profiles</button>
        <button type="button" disabled={!changed} onClick={discard}>Discard</button>
      </div>
    </form>
  );
}
