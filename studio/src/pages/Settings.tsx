import { useEffect, useRef, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { AudioChannel, AudioDevice, Config, Display } from "../lib/contracts";
import { BasicsTab } from "./settings/BasicsTab";
import { GamesTab } from "./settings/GamesTab";
import { KeysTab } from "./settings/KeysTab";
import { AdvancedTab } from "./settings/AdvancedTab";
import type { SoundSwitches } from "../lib/channels";
import { SoundTab } from "./settings/SoundTab";
import { voiceClipInvalid } from "./settings/VoiceClipSection";
import { needsRestart } from "../lib/restart";
import { useConfig } from "./useConfig";

export const TABS = ["Basics", "Keys & overlay", "Sound", "Games", "Advanced"] as const;
export type Tab = (typeof TABS)[number];

/** Why the draft cannot be saved, naming the tab to fix, or null. */
export function saveInvalid(draft: Config, voiceInstalled = true): string | null {
  if (draft.hotkeys.some((binding) => !binding.keys)) return "A hotkey has no keys. Fix it on the Keys & overlay tab.";
  if (voiceInstalled && voiceClipInvalid(draft.voice_clip)) return "A voice clipping phrase is not valid. Fix it on the Keys & overlay tab.";
  return null;
}

/** `voiceClipError` comes from the status the app polls, so it stays current while Settings is open. */
export function SettingsPage({ run, voiceClipError = null, openAt, onDirty, saveRef }: {
  run: Run;
  voiceClipError?: string | null;
  openAt?: Tab;
  /** Told whether there are unsaved changes, so the app can ask before leaving. */
  onDirty?: (dirty: boolean) => void;
  /** Filled with this page's save, so the app can save from its own question. */
  saveRef?: { current: (() => Promise<boolean>) | null };
}) {
  const { saved, draft, setDraft, reload, changed, discard, save } = useConfig(run);
  const [tab, setTab] = useState<Tab>(openAt ?? "Basics");
  const [displays, setDisplays] = useState<Display[]>([]);
  const [devices, setDevices] = useState<AudioDevice[] | null>(null);
  // The channel list last edited, so Automatic and back does not lose it.
  const keptChannels = useRef<AudioChannel[] | null>(null);
  // The switches of Automatic, for the way back from own channels.
  const keptSwitches = useRef<SoundSwitches | null>(null);
  const [taken, setTaken] = useState<string[]>([]);
  // null until known: neither the phrases nor the note about the add-on show, and the phrases are not checked.
  const [voiceInstalled, setVoiceInstalled] = useState<boolean | null>(null);
  useEffect(() => {
    api.addons().then(({ voice }) => setVoiceInstalled(voice.installed && voice.current), () => setVoiceInstalled(false));
    api.displays().then(setDisplays, () => setDisplays([]));
    // On failure the list stays unknown, so saved devices are not marked as unplugged.
    api.audioDevices().then(setDevices, () => undefined);
    api.status().then((snapshot) => setTaken(snapshot.status?.unavailable_hotkeys ?? []), () => setTaken([]));
  }, []);
  useEffect(() => { onDirty?.(changed); }, [changed, onDirty]);
  useEffect(() => () => { onDirty?.(false); }, [onDirty]);
  useEffect(() => {
    if (!saveRef) return;
    saveRef.current = async () => {
      const why = draft && saveInvalid(draft, voiceInstalled === true);
      if (why) {
        await run(() => Promise.reject(why));
        return false;
      }
      return save();
    };
    return () => { saveRef.current = null; };
  });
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

      {tab === "Basics" && <BasicsTab draft={draft} setDraft={setDraft} displays={displays} />}
      {tab === "Keys & overlay" && <KeysTab draft={draft} setDraft={setDraft} taken={taken} voiceClipError={voiceClipError} voiceInstalled={voiceInstalled} />}
      {tab === "Sound" && <SoundTab draft={draft} setDraft={setDraft} devices={devices} kept={keptChannels} switches={keptSwitches} />}
      {tab === "Games" && <GamesTab draft={draft} setDraft={setDraft} />}
      {tab === "Advanced" && <AdvancedTab draft={draft} setDraft={setDraft} run={run} reload={reload} />}

      <div className="savebar">
        <button type="submit" className="primary" disabled={!changed || saveInvalid(draft, voiceInstalled === true) !== null}>Save settings</button>
        <button type="button" disabled={!changed} onClick={discard}>Discard</button>
        {saved && needsRestart(saved, draft) && <span className="note">Saving these changes restarts the buffer, so the replay starts over.</span>}
      </div>
    </form>
  );
}
