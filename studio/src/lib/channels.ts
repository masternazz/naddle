// Pure helpers for the channel list: what to suggest, how it reads, and what it costs.
import { MAX_CHANNELS } from "./contracts";
import type { AudioChannel, AudioDevice, ChannelSource, Config, Settings } from "./contracts";

const channel = (name: string, source: ChannelSource, voice = false): AudioChannel =>
  ({ name, source, record: true, in_mix: true, volume_percent: 100, delay_ms: 0, voice });

/** Sonar's own outputs, in the order they are offered. Its "Microphone" output is not a mic. */
const SONAR: [string, string][] = [["Gaming", "Game"], ["Chat", "Voice chat"], ["Media", "Music"], ["Aux", "Aux"]];

/** Channels for the virtual mixers found among the devices; "found" names them. Nothing found gives a plain start. */
export function suggestChannels(devices: AudioDevice[], voicePrograms: string[] = [], musicPrograms: string[] = []): { found: string[]; channels: AudioChannel[] } {
  const found: string[] = [];
  const channels: AudioChannel[] = [];
  const outputs = devices.filter((d) => !d.input);

  const sonar = (kind: string, input: boolean) =>
    devices.find((d) => d.input === input && d.name.startsWith(`SteelSeries Sonar - ${kind} (`));
  const sonarOutputs = SONAR.flatMap(([kind, name]) => {
    const device = sonar(kind, false);
    return device ? [channel(name, { Output: device.id })] : [];
  });
  const sonarMic = sonar("Microphone", true);
  if (sonarOutputs.length > 0 || sonarMic) {
    found.push("SteelSeries Sonar");
    channels.push(...sonarOutputs);
    if (sonarMic) channels.push(channel("Microphone", { Input: sonarMic.id }, true));
  }

  const voicemeeter: [string, string][] = [["Voicemeeter Input (", "Voicemeeter"], ["Voicemeeter Aux Input (", "Voicemeeter Aux"], ["Voicemeeter VAIO3 Input (", "Voicemeeter VAIO3"]];
  const meeter = voicemeeter.flatMap(([prefix, name]) => {
    const device = outputs.find((d) => d.name.startsWith(prefix));
    return device ? [channel(name, { Output: device.id })] : [];
  });
  if (meeter.length > 0) {
    found.push("Voicemeeter");
    channels.push(...meeter);
  }

  // Wave Link: each channel has its own output, such as "Wave Link Music (Elgato Virtual Audio)".
  const waves = outputs.filter((d) => /^(Elgato )?Wave Link /i.test(d.name));
  if (waves.length > 0) {
    found.push("Wave Link");
    channels.push(...waves.map((d) => channel(d.name.replace(/\s*\(.*\)$/, ""), { Output: d.id })));
  }

  if (found.length === 0) {
    const music = musicPrograms.some((p) => p.trim()) ? [channel("Music", { Programs: musicPrograms })] : [];
    return { found, channels: [channel("Game", "Game"), channel("Voice chat", { Programs: voicePrograms }), ...music, channel("Microphone", { Input: null }, true)] };
  }
  return { found, channels: channels.slice(0, MAX_CHANNELS) };
}

export type SoundSwitches = Pick<Settings, "microphone" | "system_audio">;

/**
 * Settings with this channel list. The two switches of Automatic also silence a person's own channels, and are
 * not shown beside them, so they are on there. `before` is what they were, for the way back; without it the
 * microphone stays on only if the list recorded one.
 */
export function withChannels(settings: Settings, channels: AudioChannel[], before: SoundSwitches | null): Settings {
  if (channels.length > 0) return { ...settings, channels, microphone: true, system_audio: true };
  const microphone = settings.channels.some((c) => c.record && typeof c.source === "object" && "Input" in c.source);
  return { ...settings, channels, ...(before ?? { microphone, system_audio: true }) };
}

/**
 * The draft with the volumes saved by now. The settings pages do not change them, but the mixer and the overlay's
 * panel may have done so while the draft was open.
 */
export function withSavedVolumes(draft: Config, saved: Config): Config {
  const volumes = new Map(saved.defaults.channels.map((c) => [c.name, c.volume_percent]));
  const channels = draft.defaults.channels.map((c) => ({ ...c, volume_percent: volumes.get(c.name) ?? c.volume_percent }));
  return { ...draft, defaults: { ...draft.defaults, channels } };
}

/** The source in a few words for under a channel's name; `full` keeps the whole device name. */
export function describeSource(source: ChannelSource, devices: AudioDevice[], full = false): string {
  if (source === "Game") return "The game";
  if ("Programs" in source) {
    const programs = source.Programs.filter(Boolean);
    return programs.length > 0 ? `Programs: ${programs.join(", ")}` : "No programs chosen";
  }
  const id = "Output" in source ? source.Output : source.Input;
  if (id === null) return "Windows default";
  const name = devices.find((d) => d.id === id)?.name;
  if (!name) return "Device not connected";
  // The bracket at the end is the driver, which only makes the line long.
  return full ? name : name.replace(/\s*\([^()]*\)$/, "");
}

/** Track 1 is the mix, then every channel in list order. With one channel there is no mix. */
export function trackNote(channels: AudioChannel[]): string {
  if (channels.length === 0) return "";
  const names = channels.map((c, i) => `${i + (channels.length > 1 ? 2 : 1)} ${c.name}`);
  return `Tracks in the clip: ${channels.length > 1 ? "1 Mix, " : ""}${names.join(", ")}.`;
}

/** Size of a full replay in MB: video plus 192 kbit/s per audio track. Mirrors naddle-core. */
export function estimateMb(settings: Settings): number {
  let tracks: number;
  if (settings.channels.length > 0) {
    // One track per recorded channel, plus the mix when there are several.
    const recorded = settings.channels.filter((c) => c.record).length;
    tracks = recorded > 1 ? recorded + 1 : recorded;
  } else {
    // Separate audio splits what plays into game, voice chat and, with a music list, music; several sources also get a mix.
    const music = settings.music_programs.some((p) => p.trim() !== "");
    const played = settings.system_audio ? (settings.separate_audio ? 2 + Number(music) : 1) : 0;
    const sources = played + Number(settings.microphone);
    tracks = sources > 1 ? sources + 1 : sources;
  }
  const bitsPerSecond = settings.bitrate_bits_per_second + tracks * 192_000;
  return Math.round((bitsPerSecond * settings.replay_seconds) / 8 / 1_000_000);
}
