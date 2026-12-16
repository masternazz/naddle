import { describe, expect, it } from "vitest";
import { api } from "./host";
import { needsRestart } from "./restart";
import type { AudioChannel, Config } from "./contracts";

const channel: AudioChannel = { name: "Game", source: "Game", record: true, in_mix: true, voice: false, volume_percent: 100, delay_ms: 0 };
const base = async (): Promise<Config> => {
  const config = await api.settings();
  config.defaults.channels = [channel];
  return config;
};
const edited = (config: Config, edit: (next: Config) => void) => {
  const next = structuredClone(config);
  edit(next);
  return next;
};

describe("needsRestart", () => {
  it("says no for what the recorder applies live", async () => {
    const saved = await base();
    for (const edit of [
      (c: Config) => { c.defaults.focus_privacy = c.defaults.focus_privacy === "Continue" ? "PauseCapture" : "Continue"; },
      (c: Config) => { c.defaults.reserve_bytes += 1; },
      (c: Config) => { c.defaults.excluded_executables = ["other.exe"]; },
      (c: Config) => { c.defaults.voice = { ...c.defaults.voice, gain_db: c.defaults.voice.gain_db + 3 }; },
      (c: Config) => { c.defaults.show_cursor = !c.defaults.show_cursor; },
      (c: Config) => { c.defaults.channels[0] = { ...c.defaults.channels[0], record: false, in_mix: false, volume_percent: 40, delay_ms: 120 }; },
      (c: Config) => { c.hotkeys = []; },
      (c: Config) => { c.overlay = { ...c.overlay, enabled: !c.overlay.enabled }; },
      (c: Config) => { c.storage_limit_gb = 50; },
      (c: Config) => { c.save_sound = !c.save_sound; },
    ]) expect(needsRestart(saved, edited(saved, edit))).toBe(false);
  });
  it("says yes for capture, quality, sound sources and the clip folder", async () => {
    const saved = await base();
    for (const edit of [
      (c: Config) => { c.defaults.replay_seconds += 10; },
      (c: Config) => { c.defaults.frames_per_second = 30; },
      (c: Config) => { c.defaults.bitrate_bits_per_second += 1_000_000; },
      (c: Config) => { c.defaults.keyframe_seconds = 4; },
      (c: Config) => { c.defaults.microphone = !c.defaults.microphone; },
      (c: Config) => { c.defaults.channels[0] = { ...c.defaults.channels[0], name: "Other" }; },
      (c: Config) => { c.defaults.channels = []; },
      (c: Config) => { c.clip_root = "D:\\Elsewhere"; },
    ]) expect(needsRestart(saved, edited(saved, edit))).toBe(true);
  });
  it("counts a game's settings but not its name or overlay switch", async () => {
    const saved = edited(await base(), (c) => {
      c.profiles = [{ name: "Game", matcher: { FileName: "game.exe" }, overrides: { replay_seconds: null, frames_per_second: null, bitrate_bits_per_second: null, microphone: null, system_audio: null, output_height: null, hide_overlay: false } }];
    });
    expect(needsRestart(saved, edited(saved, (c) => { c.profiles[0].name = "Renamed"; c.profiles[0].overrides.hide_overlay = true; }))).toBe(false);
    expect(needsRestart(saved, edited(saved, (c) => { c.profiles[0].overrides.frames_per_second = 30; }))).toBe(true);
    expect(needsRestart(saved, edited(saved, (c) => { c.profiles = []; }))).toBe(true);
  });
});
