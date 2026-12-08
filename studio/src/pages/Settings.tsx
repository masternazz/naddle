import { useEffect, useRef, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { AudioChannel, AudioDevice, Display } from "../lib/contracts";
import { GeneralTab } from "./settings/GeneralTab";
import { AdvancedTab } from "./settings/AdvancedTab";
import type { SoundSwitches } from "../lib/channels";
import { SoundTab } from "./settings/SoundTab";
import { voiceClipInvalid } from "./settings/VoiceClipSection";
import { useConfig } from "./useConfig";

const TABS = ["General", "Sound", "Advanced"] as const;

export function SettingsPage({ run }: { run: Run }) {
  const { draft, setDraft, reload, changed, discard, save } = useConfig(run);
  const [tab, setTab] = useState<(typeof TABS)[number]>("General");
  const [displays, setDisplays] = useState<Display[]>([]);
  const [devices, setDevices] = useState<AudioDevice[] | null>(null);
  // The channel list last edited, so Automatic and back does not lose it.
  const keptChannels = useRef<AudioChannel[] | null>(null);
  // The switches of Automatic, for the way back from own channels.
  const keptSwitches = useRef<SoundSwitches | null>(null);
  const [taken, setTaken] = useState<string[]>([]);
  const [voiceClipError, setVoiceClipError] = useState<string | null>(null);
  useEffect(() => {
    api.displays().then(setDisplays, () => setDisplays([]));
    // On failure the list stays unknown, so saved devices are not marked as unplugged.
    api.audioDevices().then(setDevices, () => undefined);
    api.status().then(
      (snapshot) => {
        setTaken(snapshot.status?.unavailable_hotkeys ?? []);
        setVoiceClipError(snapshot.status?.voice_clip_error ?? null);
      },
      () => {
        setTaken([]);
        setVoiceClipError(null);
      },
    );
  }, []);
  if (!draft) return <p className="empty">Loading settings…</p>;

  return (
    <form className="form" onSubmit={(e) => { e.preventDefault(); save(); }}>
      <h1>Settings</h1>
      {/* One draft for every tab, so edits survive switching between them. */}
      <div className="tabs" role="tablist" aria-label="Settings">
        {TABS.map((name) => (
          <button key={name} type="button" role="tab" aria-selected={tab === name} onClick={() => setTab(name)}>
            {name}
          </button>
        ))}
      </div>

      {tab === "General" && (
        <GeneralTab
          draft={draft}
          setDraft={setDraft}
          displays={displays}
          taken={taken}
          voiceClipError={voiceClipError}
          run={run}
          reload={reload}
        />
      )}
      {tab === "Sound" && <SoundTab draft={draft} setDraft={setDraft} devices={devices} kept={keptChannels} switches={keptSwitches} />}
      {tab === "Advanced" && <AdvancedTab draft={draft} setDraft={setDraft} devices={devices} />}

      <div className="savebar">
        <button type="submit" className="primary" disabled={!changed || draft.hotkeys.some((binding) => !binding.keys) || voiceClipInvalid(draft.voice_clip)}>Save settings</button>
        <button type="button" disabled={!changed} onClick={discard}>Discard</button>
        <span className="note">Changing capture or quality restarts the buffer.</span>
      </div>
    </form>
  );
}
