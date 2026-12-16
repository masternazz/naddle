import { useEffect, useRef, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import { COSTS, VOICE_SIZE, costLine } from "../lib/addons";
import type { AddonInfo, Config } from "../lib/contracts";

/** Overlay and Mic clean-up are part of Naddle; Voice clipping is installed from GitHub on request. */
export function AddOnsPage({ run, voiceError }: { run: Run; voiceError: string | null }) {
  const [config, setConfig] = useState<Config | null>(null);
  const [voice, setVoice] = useState<AddonInfo | null>(null);
  const [version, setVersion] = useState<string | null>(null);
  const [progress, setProgress] = useState<number | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [removing, setRemoving] = useState(false);
  // The button pressed unmounts when the state changes, so focus goes to the card heading.
  const heading = useRef<HTMLHeadingElement>(null);

  useEffect(() => {
    api.settings().then(setConfig, (failure) => { run(() => Promise.reject(failure)); });
    api.addons().then(({ voice: info }) => setVoice(info), (failure) => { run(() => Promise.reject(failure)); });
    api.version().then(setVersion, () => setVersion(null));
  }, [run]);

  /** Writes one change on a fresh read, so the other settings are not overwritten. */
  const change = async (edit: (fresh: Config) => Config) => {
    const fresh = await api.settings();
    const next = edit(fresh);
    await api.saveSettings(next);
    setConfig(next);
  };
  const toggle = (edit: (fresh: Config, on: boolean) => Config) => (on: boolean) => { run(() => change((fresh) => edit(fresh, on)), "Saved."); };

  const install = async () => {
    setError(null);
    setProgress(0);
    try {
      await api.installAddon("voice", (done) => setProgress(Math.round(done * 100)));
      await change((fresh) => ({ ...fresh, voice_clip: { ...fresh.voice_clip, enabled: true } }));
    } catch (failure) {
      setError(String(failure));
    } finally {
      // Whatever happened, show what is on disk now.
      await api.addons().then(({ voice: info }) => setVoice(info), () => undefined);
      setProgress(null);
      heading.current?.focus();
    }
  };
  const remove = async () => {
    setError(null);
    setRemoving(true);
    try {
      await change((fresh) => ({ ...fresh, voice_clip: { ...fresh.voice_clip, enabled: false } }));
      await api.removeAddon("voice");
    } catch (failure) {
      setError(String(failure));
    } finally {
      await api.addons().then(({ voice: info }) => setVoice(info), () => undefined);
      setRemoving(false);
      heading.current?.focus();
    }
  };

  if (!config || !voice) return <p className="empty">Loading add-ons…</p>;
  const running = voice.installed && voice.current;
  const download = !version ? null : VOICE_SIZE ? `Download: ${VOICE_SIZE}. Version ${version}.` : `Download size: not measured yet. Version ${version}.`;

  return (
    <div className="form">
      <h1>Add-ons</h1>
      <p>Overlay and Mic clean-up are part of Naddle. Voice clipping is a download: Naddle fetches it from GitHub only when you press Install.</p>

      <section className="card" aria-labelledby="addon-overlay">
        <h2 id="addon-overlay">Overlay</h2>
        <p>Shows a dot while Naddle records, and short messages, in a window over the game. Nothing is drawn inside the game.</p>
        <p className="note">{costLine(COSTS.overlay)}</p>
        <label className="check">
          <input type="checkbox" role="switch" checked={config.overlay.enabled}
            onChange={(e) => toggle((fresh, on) => ({ ...fresh, overlay: { ...fresh.overlay, enabled: on } }))(e.target.checked)} />
          Overlay on
        </label>
      </section>

      <section className="card" aria-labelledby="addon-cleanup">
        <h2 id="addon-cleanup">Mic clean-up</h2>
        <p>Removes background noise from your microphone in clips. More microphone settings are in Settings, Sound.</p>
        <p className="note">{costLine(COSTS.cleanup)}</p>
        <label className="check">
          <input type="checkbox" role="switch" checked={config.defaults.voice.noise_suppression}
            onChange={(e) => toggle((fresh, on) => ({ ...fresh, defaults: { ...fresh.defaults, voice: { ...fresh.defaults.voice, noise_suppression: on } } }))(e.target.checked)} />
          Mic clean-up on
        </label>
      </section>

      <section className="card" aria-labelledby="addon-voice">
        <h2 id="addon-voice" ref={heading} tabIndex={-1}>Voice clipping</h2>
        <p>Say a phrase such as "clip that" to save a replay, then say a name for the clip. Windows speech recognition listens on this PC; nothing is sent anywhere.</p>
        <p className="note">{costLine(COSTS.voice)}</p>
        {!voice.installed && download && <p className="note">{download}</p>}
        {voice.installed && !voice.current && <p className="note">This copy is from another version of Naddle, so it does not run.</p>}
        {running && (
          <>
            <label className="check">
              <input type="checkbox" role="switch" checked={config.voice_clip.enabled}
                onChange={(e) => toggle((fresh, on) => ({ ...fresh, voice_clip: { ...fresh.voice_clip, enabled: on } }))(e.target.checked)} />
              Voice clipping on
            </label>
            <p className="note">Its phrases are in Settings, Keys &amp; overlay.</p>
          </>
        )}
        {voiceError && <p className="taken" role="status">{voiceError}</p>}
        {error && <p className="taken" role="alert">{error}</p>}
        <div className="actions">
          {!running && (
            <button type="button" className="primary" disabled={progress !== null || removing} onClick={install}>
              {progress !== null ? `Installing… ${progress}%` : voice.installed ? "Install again" : "Install"}
            </button>
          )}
          {voice.installed && <button type="button" disabled={progress !== null || removing} onClick={remove}>Remove</button>}
        </div>
      </section>
    </div>
  );
}
