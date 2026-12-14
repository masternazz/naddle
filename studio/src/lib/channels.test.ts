import { describe, expect, it } from "vitest";
import { describeSource, estimateMb, suggestChannels, trackNote, withChannels, withSavedVolumes } from "./channels";
import type { AudioChannel, AudioDevice, Settings } from "./contracts";
import { demoApi } from "./demo";

const dev = (id: string, name: string, input = false): AudioDevice => ({ id, name, input, default: false });
const SONAR = "(SteelSeries Sonar Virtual Audio Device)";
const ordinary = [
  dev("spk", "Speakers (Focusrite USB Audio)"),
  dev("in12", "Analogue 1 + 2 (Focusrite USB Audio)", true),
  dev("cable", "CABLE Input (VB-Audio Virtual Cable)"),
];
const sonar = [
  ...["Gaming", "Chat", "Media", "Aux", "Microphone"].map((k) => dev(`out-${k}`, `SteelSeries Sonar - ${k} ${SONAR}`)),
  dev("sonar-mic", `SteelSeries Sonar - Microphone ${SONAR}`, true),
];

describe("suggested channels", () => {
  it("names the owner's Sonar channels and never takes the Sonar Microphone output", () => {
    const { found, channels } = suggestChannels([...ordinary, ...sonar]);
    expect(found).toEqual(["SteelSeries Sonar"]);
    expect(channels.map((c) => c.name)).toEqual(["Game", "Voice chat", "Music", "Aux", "Microphone"]);
    expect(channels.map((c) => c.source)).toEqual([
      { Output: "out-Gaming" }, { Output: "out-Chat" }, { Output: "out-Media" }, { Output: "out-Aux" }, { Input: "sonar-mic" },
    ]);
    expect(channels[4].voice).toBe(true);
    expect(channels.slice(0, 4).every((c) => !c.voice && c.record && c.in_mix && c.volume_percent === 100)).toBe(true);
  });

  it("offers nothing from Sonar when only its Microphone output exists", () => {
    const only = [dev("x", `SteelSeries Sonar - Microphone ${SONAR}`)];
    expect(suggestChannels(only).found).toEqual([]);
  });

  it("finds Voicemeeter and Wave Link", () => {
    const { found, channels } = suggestChannels([
      ...ordinary,
      dev("vm1", "Voicemeeter Input (VB-Audio Voicemeeter VAIO)"),
      dev("vm2", "Voicemeeter Aux Input (VB-Audio Voicemeeter AUX VAIO)"),
      dev("vm3", "Voicemeeter VAIO3 Input (VB-Audio Voicemeeter VAIO3)"),
      dev("wl", "Wave Link Music (Elgato Virtual Audio)"),
    ]);
    expect(found).toEqual(["Voicemeeter", "Wave Link"]);
    expect(channels.map((c) => c.name)).toEqual(["Voicemeeter", "Voicemeeter Aux", "Voicemeeter VAIO3", "Wave Link Music"]);
  });

  it("starts from game, voice chat, music and microphone otherwise", () => {
    const { found, channels } = suggestChannels(ordinary, ["Discord.exe"], ["Spotify.exe"]);
    expect(found).toEqual([]);
    expect(channels.map((c) => [c.name, c.source, c.voice])).toEqual([
      ["Game", "Game", false], ["Voice chat", { Programs: ["Discord.exe"] }, false],
      ["Music", { Programs: ["Spotify.exe"] }, false], ["Microphone", { Input: null }, true],
    ]);
    // No music programs, no Music channel.
    expect(suggestChannels(ordinary, ["Discord.exe"]).channels.map((c) => c.name)).toEqual(["Game", "Voice chat", "Microphone"]);
    // A list of only blanks is no list.
    expect(suggestChannels(ordinary, ["Discord.exe"], ["  ", ""]).channels.map((c) => c.name)).toEqual(["Game", "Voice chat", "Microphone"]);
  });
});

describe("channel words", () => {
  it("describes sources with real device names", () => {
    const all = [...ordinary, ...sonar];
    expect(describeSource("Game", all)).toBe("The game");
    expect(describeSource({ Output: "out-Media" }, all)).toBe("SteelSeries Sonar - Media");
    expect(describeSource({ Output: "out-Media" }, all, true)).toContain("(SteelSeries Sonar Virtual Audio Device)");
    expect(describeSource({ Input: null }, all)).toBe("Windows default");
    expect(describeSource({ Output: "gone" }, all)).toBe("Device not connected");
    expect(describeSource({ Programs: ["Discord.exe", ""] }, all)).toBe("Programs: Discord.exe");
  });

  it("numbers tracks with the mix first, and no mix for one channel", () => {
    const [a, b] = suggestChannels(sonar).channels;
    expect(trackNote([a, b])).toBe("Tracks in the clip: 1 Mix, 2 Game, 3 Voice chat.");
    expect(trackNote([a])).toBe("Tracks in the clip: 1 Game.");
  });
});

describe("own channels", () => {
  it("are not silenced by the switches of Automatic, which come back with it", async () => {
    const off = { microphone: false, system_audio: false };
    const automatic: Settings = { ...(await demoApi().settings()).defaults, channels: [], ...off };
    const own = withChannels(automatic, suggestChannels(sonar).channels, off);
    expect(own).toMatchObject({ microphone: true, system_audio: true });
    expect(withChannels(own, [], off)).toMatchObject({ channels: [], ...off });
    // After a restart the switches are not known: no microphone unless the list recorded one.
    expect(withChannels(own, [], null).microphone).toBe(true);
    const game = own.channels.filter((c) => c.name === "Game");
    expect(withChannels({ ...own, channels: game }, [], null).microphone).toBe(false);
  });
});

describe("volumes changed elsewhere", () => {
  it("are kept when an older draft is saved, and nothing else is", async () => {
    const config = await demoApi().settings();
    const channels = suggestChannels(sonar).channels;
    const draft = { ...config, save_sound: false, defaults: { ...config.defaults, channels: [channels[1], { ...channels[0], name: "New" }] } };
    const louder = channels.map((c) => ({ ...c, record: false, volume_percent: 140 }));
    const saved = withSavedVolumes(draft, { ...config, defaults: { ...config.defaults, channels: louder } });
    expect(saved.save_sound).toBe(false);
    expect(saved.defaults.channels.map((c) => [c.name, c.record, c.volume_percent])).toEqual([["Voice chat", true, 140], ["New", true, 100]]);
  });
});

describe("size estimate", () => {
  const base = async (channels: AudioChannel[]): Promise<Settings> =>
    ({ ...(await demoApi().settings()).defaults, bitrate_bits_per_second: 8_000_000, replay_seconds: 100, channels });

  it("counts recorded channels plus a mix, like naddle-core", async () => {
    const [a, b, c] = suggestChannels(sonar).channels;
    const mb = async (list: AudioChannel[]) => estimateMb(await base(list));
    // 100 s at (8 Mbps + tracks * 192 kbps)
    expect(await mb([a, b, c])).toBe(Math.round(((8_000_000 + 4 * 192_000) * 100) / 8 / 1e6));
    expect(await mb([a, { ...b, record: false }])).toBe(Math.round(((8_000_000 + 192_000) * 100) / 8 / 1e6));
  });

  it("counts the Music track of Automatic, like naddle-core", async () => {
    const automatic = await base([]);
    // 100 s at (8 Mbps + mix, game, voice chat, music and microphone at 192 kbps)
    expect(estimateMb(automatic)).toBe(Math.round(((8_000_000 + 5 * 192_000) * 100) / 8 / 1e6));
    expect(estimateMb({ ...automatic, music_programs: [] })).toBe(Math.round(((8_000_000 + 4 * 192_000) * 100) / 8 / 1e6));
  });
});
