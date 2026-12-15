import { useEffect, useRef, useState, type MutableRefObject } from "react";
import type { AudioChannel, AudioDevice, Config, Profile, Settings, VoiceSettings } from "../../lib/contracts";
import { micChoice, probablyCleaned } from "../../lib/advanced";
import { suggestChannels, withChannels, type SoundSwitches } from "../../lib/channels";
import { api } from "../../lib/host";
import { ChannelList } from "./ChannelList";
import { ProgramPicker } from "./ProgramPicker";
import { DeviceSelect } from "../DeviceSelect";

/** Mirrors the limit in naddle-windows. */
const MAX_SOUND_BYTES = 2 << 20;

/** The program a profile matches, such as `aim.exe`. */
const profileProgram = ({ matcher }: Profile) =>
  "FileName" in matcher ? matcher.FileName : matcher.ExactPath.split(/[\\/]/).pop() ?? "";

/** The sound of a saved clip: on or off, how loud, and which one. */
export function SaveSound({ draft, setDraft }: { draft: Config; setDraft: (next: Config) => void }) {
  const [problem, setProblem] = useState<string | null>(null);
  const picker = useRef<HTMLInputElement>(null);
  const choose = async (file: File | undefined) => {
    if (!file) return;
    if (file.size > MAX_SOUND_BYTES) return setProblem("The file is larger than 2 MB. Choose a shorter sound.");
    setProblem(null);
    try {
      await api.chooseSaveSound(new Uint8Array(await file.arrayBuffer()));
      setDraft({ ...draft, own_save_sound: true });
    } catch (error) {
      setProblem(String(error));
    }
  };
  return (
    <>
      <label className="check">
        <input type="checkbox" checked={draft.save_sound}
          onChange={(e) => setDraft({ ...draft, save_sound: e.target.checked })} />
        Play a sound when a clip is saved
      </label>
      {draft.save_sound && (
        <>
          <label>
            Volume: {draft.save_sound_volume}%
            <input type="range" min={0} max={100} step={5} value={draft.save_sound_volume}
              onChange={(e) => setDraft({ ...draft, save_sound_volume: Number(e.target.value) })} />
          </label>
          <p className="note">{draft.own_save_sound ? "Your own sound." : "The Naddle sound."}</p>
          <div className="actions">
            <button type="button" onClick={() => void api.playSaveSound(draft.save_sound_volume, draft.own_save_sound)}>Play</button>
            <button type="button" onClick={() => picker.current?.click()}>Choose your own sound…</button>
            <input ref={picker} type="file" accept=".wav,audio/wav" hidden aria-label="Sound file"
              onChange={(e) => {
                void choose(e.target.files?.[0]);
                e.target.value = "";
              }} />
            {draft.own_save_sound && (
              <button type="button" onClick={() => setDraft({ ...draft, own_save_sound: false })}>Use the default sound</button>
            )}
          </div>
          <p className="note">A WAV file, at most 3 seconds and 2 MB. Naddle keeps a copy, so you can move or delete the original.</p>
          {problem && <p className="taken" role="alert">{problem}</p>}
        </>
      )}
      <p className="note">It plays as soon as a save starts. Recording what the computer plays can pick it up, so it may be heard in the next clip. Separate tracks for a game leave it out.</p>
    </>
  );
}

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
  const setVoice = (edit: Partial<VoiceSettings>) => set({ voice: { ...settings.voice, ...edit } });
  const voice = settings.voice;
  // What the owner's mixer program offers, or a plain start.
  const suggestion = suggestChannels(devices ?? [], settings.voice_programs.filter((p) => p.trim()), settings.music_programs.filter((p) => p.trim()));
  const setChannels = (channels: AudioChannel[]) => {
    if (!own) switches.current = { microphone: settings.microphone, system_audio: settings.system_audio };
    set(withChannels(settings, channels, switches.current));
  };

  // The wait for a measurement is long; the result goes into whatever the draft is by then.
  const draftNow = useRef(draft);
  draftNow.current = draft;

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
      const now = draftNow.current;
      setDraft({ ...now, defaults: { ...now.defaults, voice: { ...now.defaults.voice, gate: true, gate_open_db: level } } });
      setMeasured(`Done. The silence-when-quiet switch is now on and opens at ${level} dB. Save to keep it.`);
    } catch (error) {
      setMeasured(`Could not measure: ${String(error)}`);
    } finally {
      clearInterval(tick);
      setCount(null);
    }
  };

  // The programs Windows lists as playing sound: asked when this page opens, and by Look again.
  const [playing, setPlaying] = useState<string[] | null>(null);
  // Only the newest answer counts, and none after the page is gone. When Windows does not answer, no list is shown.
  const latest = useRef(0);
  const look = () => {
    const mine = ++latest.current;
    void api.playingPrograms().then(
      (names) => { if (mine === latest.current) setPlaying(names); },
      () => { if (mine === latest.current) setPlaying(null); },
    );
  };
  useEffect(() => {
    look();
    return () => { latest.current++; };
  }, []);

  // The voice chat and music lists are not offered a program on either list or a game with a profile: its sound
  // would land on two tracks. The game being recorded without a profile is known only to the recorder, while it runs.
  const taken = new Set(
    [...settings.voice_programs, ...settings.music_programs, ...draft.profiles.map(profileProgram)].map((name) => name.trim().toLowerCase()),
  );
  const free = playing && playing.filter((name) => !taken.has(name.toLowerCase()));

  return (
    <>
      <fieldset>
        <legend>Sound</legend>
        <label className="check">
          <input type="radio" name="sound-mode" checked={!own} onChange={() => {
            kept.current = settings.channels;
            setChannels([]);
          }} />
          Automatic: game, voice chat, music and microphone
        </label>
        <label className="check">
          <input type="radio" name="sound-mode" checked={own} onChange={() => !own && setChannels(kept.current ?? suggestion.channels)} />
          My own channels
        </label>
        <SaveSound draft={draft} setDraft={setDraft} />
      </fieldset>

      {own ? (
        <ChannelList channels={settings.channels} devices={devices} onChange={setChannels}
          offer={suggestion.found.length > 0 ? suggestion : null} playing={playing} onLook={look} />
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
            Separate tracks for game, voice chat, music and microphone
          </label>
          <p className="note">
            With separate tracks, the first running program on each list gets its own track, and other programs are
            not recorded while a game is recorded. Needs Windows 10 build 20348 or Windows 11.
          </p>
          {settings.separate_audio && (
            <>
              <ProgramPicker label="Voice chat programs, one per line" placeholder="Discord.exe" rows={4}
                value={settings.voice_programs} onChange={(next) => set({ voice_programs: next })}
                playing={free} onLook={look} />
              <ProgramPicker label="Music programs, one per line" placeholder="Spotify.exe" rows={2}
                value={settings.music_programs} onChange={(next) => set({ music_programs: next })}
                playing={free} onLook={look} />
            </>
          )}
          {suggestion.found.length > 0 && (
            <button type="button" onClick={() => setChannels(suggestion.channels)}>
              Use my {suggestion.found.join(" and ")} channels
            </button>
          )}
        </fieldset>
      )}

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
          <p className="note">There is no microphone channel to measure. Mark one as your microphone on this tab.</p>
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
    </>
  );
}
