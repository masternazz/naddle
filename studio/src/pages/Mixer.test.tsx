import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { suggestChannels } from "../lib/channels";
import { api } from "../lib/host";
import { Mixer } from "./Mixer";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

async function withChannels() {
  const config = await api.settings();
  config.defaults.channels = suggestChannels(await api.audioDevices()).channels;
  await api.saveSettings(config);
}

describe("mixer", () => {
  it("saves a toggle on its own, even when the recorder is not running, and touches nothing else", async () => {
    await withChannels();
    const save = vi.spyOn(api, "saveSettings");
    const run = vi.fn(async (action: () => Promise<unknown>) => (await action(), true));
    render(<Mixer status={null} run={run} />);
    const music = await screen.findByRole("button", { name: "Music record" });
    expect(music.getAttribute("aria-pressed")).toBe("true");
    expect(screen.getByText("Levels show while a game is recorded.")).toBeTruthy();

    // A hotkey changed in settings after this page loaded must survive the save.
    const config = await api.settings();
    config.hotkeys = [];
    await api.saveSettings(config);
    save.mockClear();

    fireEvent.click(music);
    expect(screen.getByRole("button", { name: "Music record" }).textContent).toBe("Off");
    expect(save).not.toHaveBeenCalled();
    await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
    const saved = save.mock.calls[0][0];
    expect(saved.defaults.channels.map((c) => c.record)).toEqual([true, true, false, true, true]);
    expect(saved.hotkeys).toEqual([]);
  });

  it("saves a run of slider moves once", async () => {
    await withChannels();
    const save = vi.spyOn(api, "saveSettings");
    save.mockClear();
    render(<Mixer status={null} run={async (action) => (await action(), true)} />);
    const slider = await screen.findByLabelText("Game volume");
    for (const value of ["120", "150", "180"]) fireEvent.change(slider, { target: { value } });
    expect(screen.getByText("180%")).toBeTruthy();
    await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
    expect(save.mock.calls[0][0].defaults.channels[0].volume_percent).toBe(180);
  });
});

describe("mixer and overlay", () => {
  it("shows a volume the overlay changed as soon as the window is in front again", async () => {
    await withChannels();
    render(<Mixer status={null} run={async (action) => (await action(), true)} />);
    const slider = (await screen.findByLabelText("Game volume")) as HTMLInputElement;
    const config = await api.settings();
    config.defaults.channels[0].volume_percent = 60;
    await api.saveSettings(config);
    fireEvent.focus(window);
    await waitFor(() => expect(slider.value).toBe("60"));
  });
});

describe("mixer saves", () => {
  it("never lets a slow save hide the first change from the next one", async () => {
    await withChannels();
    const real = api.saveSettings.bind(api);
    vi.spyOn(api, "saveSettings").mockImplementation(async (config) => {
      await new Promise((done) => setTimeout(done, 400));
      await real(config);
    });
    render(<Mixer status={null} run={async (action) => (await action(), true)} />);
    fireEvent.click(await screen.findByRole("button", { name: "Game record" }));
    await new Promise((done) => setTimeout(done, 300)); // first save is now under way
    fireEvent.click(screen.getByRole("button", { name: "Music in mix" }));
    await waitFor(async () => {
      const [game, , music] = (await api.settings()).defaults.channels;
      expect([game.record, music.in_mix]).toEqual([false, false]);
    }, { timeout: 3000 });
  });
});
