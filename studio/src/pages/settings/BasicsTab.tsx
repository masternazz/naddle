import { useEffect, useState } from "react";
import { api } from "../../lib/host";
import { START_LIMIT_GB, changeAutostart, overLimit } from "../../lib/advanced";
import { estimateMb } from "../../lib/channels";
import type { Config, Display, FocusPrivacy, Settings } from "../../lib/contracts";
import { size } from "../../lib/format";
import { PRESETS, presetOf, type Preset } from "../../lib/quality";

const GB = 1024 ** 3;

export function displayLabel(display: Display, index: number): string {
  const name = display.name.trim();
  const size = `${display.width}×${display.height}`;
  if (name) {
    return `Screen ${index + 1}: ${name} (${size}${display.primary ? ", main" : ""})`;
  }
  return `Screen ${index + 1}: ${size}${display.primary ? " (main)" : ""}`;
}

export function BasicsTab({ draft, setDraft, displays }: {
  draft: Config;
  setDraft: (next: Config) => void;
  displays: Display[];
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
        <legend>What to record</legend>
        <label>
          Source
          <select value={capture}
            onChange={(e) => set({ capture: e.target.value === "AutoGame" ? "AutoGame" : { Display: e.target.value } })}>
            <option value="AutoGame">Auto Game (games, full-screen and profiled apps)</option>
            {displays.map((display, index) => (
              <option key={display.id} value={display.id}>
                {displayLabel(display, index)}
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
      </fieldset>

      <fieldset>
        <legend>Storage</legend>
        <label>
          Clip folder (full path)
          <input required value={draft.clip_root} onChange={(e) => setDraft({ ...draft, clip_root: e.target.value })} />
        </label>
        {/* Outside the label, so the field's name is only "Clip folder (full path)". */}
        <button type="button" onClick={async () => {
          const picked = await api.pickFolder(draft.clip_root).catch(() => null);
          if (picked) setDraft({ ...draft, clip_root: picked });
        }}>Browse</button>
        <label>
          Pause recording below (GB free)
          <input type="number" min={0} step={0.5} required value={settings.reserve_bytes / GB}
            onChange={(e) => set({ reserve_bytes: Math.round(Number(e.target.value) * GB) })} />
        </label>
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
