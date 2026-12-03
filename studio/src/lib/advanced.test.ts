import { describe, expect, it } from "vitest";
import { changeAutostart, micChoice, overLimit, probablyCleaned } from "./advanced";
import type { AudioChannel, Settings } from "./contracts";
import { demoApi } from "./demo";

const base = async (): Promise<Settings> => (await demoApi().settings()).defaults;
const ch = (name: string, source: AudioChannel["source"], voice: boolean, record = true): AudioChannel =>
  ({ name, source, record, in_mix: true, volume_percent: 100, delay_ms: 0, voice });

describe("which microphone is measured", () => {
  it("uses microphone_device in Automatic, and nothing when the mic is off", async () => {
    const s = await base();
    expect(micChoice({ ...s, microphone_device: "m1" })).toEqual({ kind: "device", id: "m1" });
    expect(micChoice({ ...s, microphone: false })).toEqual({ kind: "none" });
  });

  it("uses the channel marked as the microphone, not the first input", async () => {
    const s = await base();
    const channels = [ch("Music", { Input: "cable" }, false), ch("Mic", { Input: "sonar-mic" }, true)];
    expect(micChoice({ ...s, microphone_device: "ignored", channels })).toEqual({ kind: "device", id: "sonar-mic" });
  });

  it("says none without a recorded microphone channel", async () => {
    const s = await base();
    expect(micChoice({ ...s, channels: [ch("Game", "Game", false)] })).toEqual({ kind: "none" });
    expect(micChoice({ ...s, channels: [ch("Mic", { Input: null }, true, false)] })).toEqual({ kind: "none" });
  });
});

describe("storage and hints", () => {
  it("warns only when use is over the limit", () => {
    const gb = 1024 ** 3;
    expect(overLimit(60 * gb, 50)).toContain("over 50 GB");
    expect(overLimit(50 * gb, 50)).toBeNull();
    expect(overLimit(500 * gb, null)).toBeNull();
  });

  it("recognises mixers that clean the mic", () => {
    expect(probablyCleaned("SteelSeries Sonar - Microphone (X)")).toBe(true);
    expect(probablyCleaned("Microphone (NVIDIA Broadcast)")).toBe(true);
    expect(probablyCleaned("Analogue 1 + 2 (Focusrite)")).toBe(false);
    expect(probablyCleaned(undefined)).toBe(false);
  });
});

describe("start with Windows", () => {
  it("keeps the switch when it works", async () => {
    expect(await changeAutostart(async () => {}, true)).toEqual({ on: true, error: null });
  });
  it("puts the switch back and shows the reason when it fails", async () => {
    const result = await changeAutostart(async () => { throw "access denied"; }, true);
    expect(result.on).toBe(false);
    expect(result.error).toContain("access denied");
  });
});
