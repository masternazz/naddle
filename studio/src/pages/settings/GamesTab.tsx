import { useEffect, useState } from "react";
import { api } from "../../lib/host";
import type { Config, Overrides, Profile, Settings } from "../../lib/contracts";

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

export function GamesTab({ draft, setDraft }: { draft: Config; setDraft: (next: Config) => void }) {
  const profiles = draft.profiles;
  const update = (next: Profile[]) => setDraft({ ...draft, profiles: next });
  const edit = (index: number, change: Partial<Profile>) =>
    update(profiles.map((profile, i) => (i === index ? { ...profile, ...change } : profile)));
  const defaults = draft.defaults;
  const setDefaults = (edit: Partial<Settings>) => setDraft({ ...draft, defaults: { ...defaults, ...edit } });

  const [running, setRunning] = useState<string[] | null>(null);
  const look = () => { api.runningPrograms().then(setRunning, () => setRunning([])); };
  useEffect(() => { look(); }, []);
  const known = new Set(profiles.map((p) => ("FileName" in p.matcher ? p.matcher.FileName : p.matcher.ExactPath.split(/[\\/]/).pop() ?? "").toLowerCase()));
  const offered = (running ?? []).filter((name) => !known.has(name.toLowerCase()));
  const add = (program: string) => update([...profiles, {
    name: program.replace(/\.exe$/i, ""), matcher: { FileName: program }, overrides: INHERIT,
  }]);

  return (
    <>
      <p className="note">
        A profile gives one program its own settings, and lets Auto Game record it even in a window. Empty fields use
        your normal settings.
      </p>

      <fieldset>
        <legend>Add a game</legend>
        {running !== null && (
          <div role="group" aria-labelledby="running-now">
            <h2 id="running-now">Running now</h2>
            {offered.map((name) => (
              <button key={name} type="button" onClick={() => add(name)}>{name}</button>
            ))}
            {offered.length === 0 && <p className="note">{running.length === 0 ? "No other program has a window open." : "Every program with a window open already has a profile."}</p>}
          </div>
        )}
        <button type="button" onClick={look}>Look again</button>
        <button type="button"
          onClick={() => update([...profiles, { name: "", matcher: { FileName: "" }, overrides: INHERIT }])}>
          Type a name instead
        </button>
      </fieldset>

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

      <fieldset>
        <legend>Never record</legend>
        <label>
          Programs Auto Game ignores, one per line
          <textarea rows={3} placeholder="chat.exe" value={defaults.excluded_executables.join("\n")}
            onChange={(e) => setDefaults({ excluded_executables: e.target.value.split("\n") })} />
        </label>
      </fieldset>
    </>
  );
}
