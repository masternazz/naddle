import type { MutableRefObject } from "react";
import type { AudioChannel, AudioDevice, Config, Settings } from "../../lib/contracts";
import { suggestChannels, withChannels, type SoundSwitches } from "../../lib/channels";
import { ChannelList } from "./ChannelList";
import { DeviceSelect } from "../DeviceSelect";

export function SoundTab({ draft, setDraft, devices, kept, switches }: {
  draft: Config;
  setDraft: (next: Config) => void;
  devices: AudioDevice[] | null;
  kept: MutableRefObject<AudioChannel[] | null>;
  switches: MutableRefObject<SoundSwitches | null>;
}) {
  const settings = draft.defaults;
  const set = (edit: Partial<Settings>) => setDraft({ ...draft, defaults: { ...settings, ...edit } });
  const own = settings.channels.length > 0;
  // What the owner's mixer program offers, or a plain start.
  const suggestion = suggestChannels(devices ?? [], settings.voice_programs.filter(Boolean));
  const setChannels = (channels: AudioChannel[]) => {
    if (!own) switches.current = { microphone: settings.microphone, system_audio: settings.system_audio };
    set(withChannels(settings, channels, switches.current));
  };

  return (
    <>
      <fieldset>
        <legend>Sound</legend>
        <label className="check">
          <input type="radio" name="sound-mode" checked={!own} onChange={() => {
            kept.current = settings.channels;
            setChannels([]);
          }} />
          Automatic: game, voice chat and microphone
        </label>
        <label className="check">
          <input type="radio" name="sound-mode" checked={own} onChange={() => !own && setChannels(kept.current ?? suggestion.channels)} />
          My own channels
        </label>
        <label className="check">
          <input type="checkbox" checked={draft.save_sound}
            onChange={(e) => setDraft({ ...draft, save_sound: e.target.checked })} />
          Play a sound when a clip is saved
        </label>
        <p className="note">The sound is picked up by the system sound recording, so it can appear at the start of the next clip.</p>
      </fieldset>

      {own ? (
        <ChannelList channels={settings.channels} devices={devices} onChange={setChannels}
          offer={suggestion.found.length > 0 ? suggestion : null} />
      ) : (
        <fieldset>
          <legend>Automatic</legend>
          <label className="check">
            <input type="checkbox" checked={settings.system_audio}
              onChange={(e) => set({ system_audio: e.target.checked })} />
            Record what the computer plays
          </label>
          <label className="check">
            <input type="checkbox" checked={settings.microphone}
              onChange={(e) => set({ microphone: e.target.checked })} />
            Record the microphone
          </label>
          <DeviceSelect label="Microphone" devices={devices} input={true} value={settings.microphone_device}
            onChange={(next) => set({ microphone_device: next })} />
          <DeviceSelect label="Speakers or headphones" devices={devices} input={false} value={settings.output_device}
            onChange={(next) => set({ output_device: next })} />
          <label className="check">
            <input type="checkbox" checked={settings.separate_audio}
              onChange={(e) => set({ separate_audio: e.target.checked })} />
            Separate tracks for game, voice chat and microphone
          </label>
          <p className="note">
            With separate tracks, other programs, such as music, are left out while a game is recorded.
            Needs Windows 10 build 20348 or Windows 11.
          </p>
          {settings.separate_audio && (
            <label>
              Voice chat programs, one per line
              <textarea rows={4} placeholder="Discord.exe" value={settings.voice_programs.join("\n")}
                onChange={(e) => set({ voice_programs: e.target.value.split("\n") })} />
            </label>
          )}
          {suggestion.found.length > 0 && (
            <button type="button" onClick={() => setChannels(suggestion.channels)}>
              Use my {suggestion.found.join(" and ")} channels
            </button>
          )}
        </fieldset>
      )}
    </>
  );
}
