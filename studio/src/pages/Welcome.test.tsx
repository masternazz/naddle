import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "../lib/host";
import { PRESETS } from "../lib/quality";
import { firstStart, Welcome } from "./Welcome";

afterEach(() => { cleanup(); vi.restoreAllMocks(); });

const pick = (d: typeof PRESETS.Low) => ({ output_height: d.output_height, frames_per_second: d.frames_per_second, bitrate_bits_per_second: d.bitrate_bits_per_second });

describe("firstStart", () => {
  it("sets the recommended quality once and then returns null", async () => {
    const config = await api.settings();
    let stored = { ...config, welcome_pending: true };
    vi.spyOn(api, "settings").mockImplementation(async () => stored);
    vi.spyOn(api, "recommendedQuality").mockResolvedValue("Medium");
    const save = vi.spyOn(api, "saveSettings").mockImplementation(async (c) => { stored = c; });
    const facts = await firstStart();
    expect(facts?.preset).toBe("Medium");
    expect(facts?.folder).toBe(config.clip_root);
    expect(save).toHaveBeenCalledTimes(1);
    const saved = save.mock.calls[0][0];
    expect(saved.welcome_pending).toBe(false);
    expect(saved.defaults).toMatchObject(PRESETS.Medium);
    expect({ ...saved, welcome_pending: true, defaults: { ...saved.defaults, ...pick(config.defaults) } })
      .toEqual({ ...config, welcome_pending: true });
    expect(await firstStart()).toBeNull();
    expect(save).toHaveBeenCalledTimes(1);
  });

  it("does nothing when the first start is done", async () => {
    const config = await api.settings();
    vi.spyOn(api, "settings").mockResolvedValue({ ...config, welcome_pending: false });
    const ask = vi.spyOn(api, "recommendedQuality");
    const save = vi.spyOn(api, "saveSettings");
    expect(await firstStart()).toBeNull();
    expect(ask).not.toHaveBeenCalled();
    expect(save).not.toHaveBeenCalled();
  });

  it("keeps a change another writer made while the recommendation was worked out", async () => {
    const config = await api.settings();
    const first = { ...config, welcome_pending: true };
    const second = { ...first, save_sound: !first.save_sound };
    vi.spyOn(api, "settings").mockResolvedValueOnce(first).mockResolvedValueOnce(second);
    vi.spyOn(api, "recommendedQuality").mockResolvedValue("Low");
    const save = vi.spyOn(api, "saveSettings").mockResolvedValue();
    await firstStart();
    expect(save.mock.calls[0][0].save_sound).toBe(second.save_sound);
  });

  it("uses Medium when the recommendation fails", async () => {
    const config = await api.settings();
    vi.spyOn(api, "settings").mockResolvedValue({ ...config, welcome_pending: true });
    vi.spyOn(api, "recommendedQuality").mockRejectedValue(new Error("no"));
    vi.spyOn(api, "saveSettings").mockResolvedValue();
    const facts = await firstStart();
    expect(facts?.preset).toBe("Medium");
    expect(facts?.picked).toBe(false);
  });
});

describe("Welcome", () => {
  const facts = { keys: "F9", seconds: 30, folder: "C:\\Clips", preset: "High" as const, picked: true };

  it("shows the lines and sends each Change to its tab", () => {
    const onChange = vi.fn();
    const onDone = vi.fn();
    render(<Welcome facts={facts} recording onChange={onChange} onDone={onDone} />);
    expect(screen.getByText("Naddle is recording.")).toBeTruthy();
    expect(screen.getByText(/F9 saves the last 30 s\./)).toBeTruthy();
    expect(screen.getByText(/Clips go to C:\\Clips\./)).toBeTruthy();
    expect(screen.getByText(/Quality: High, picked for this PC\./)).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Change the save key" }));
    fireEvent.click(screen.getByRole("button", { name: "Change the clip folder" }));
    fireEvent.click(screen.getByRole("button", { name: "Change the quality" }));
    expect(onChange.mock.calls.map((c) => c[0])).toEqual(["Keys & overlay", "Basics", "Basics"]);
    fireEvent.click(screen.getByRole("button", { name: "Done" }));
    expect(onDone).toHaveBeenCalled();
  });

  it("hides the recording line and says when no key saves", () => {
    render(<Welcome facts={{ ...facts, keys: null }} recording={false} onChange={() => {}} onDone={() => {}} />);
    expect(screen.queryByText("Naddle is recording.")).toBeNull();
    expect(screen.getByText(/No key saves a replay yet\./)).toBeTruthy();
  });
});
