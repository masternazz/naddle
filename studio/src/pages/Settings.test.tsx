import { act, cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { api } from "../lib/host";
import type { Run } from "../App";
import { SettingsPage, TABS } from "./Settings";

afterEach(() => { cleanup(); vi.restoreAllMocks(); });

const run: Run = async (action) => (await action(), true);

const where: Record<string, RegExp[]> = {
  Basics: [/Source/i, /Keep the last/i, /Quality preset/i, /Clip folder/i, /Start with Windows/i, /Pause recording below/i, /Limit the space/i],
  "Keys & overlay": [/Keys for the panel|on top of the game/i, /Voice clipping|voice clip/i, /Add hotkey/i],
  Sound: [/Automatic/i, /Remove background noise/i, /Microphone volume/i],
  Games: [/Never record|Programs Auto Game ignores/i, /Add a game/i],
  Advanced: [/Encoder/i, /Video format/i, /Keyframe/i, /Check for updates/i],
};

const has = (pattern: RegExp) =>
  screen.queryAllByLabelText(pattern).length > 0 || screen.queryAllByText(pattern).length > 0 ||
  screen.queryAllByRole("button", { name: pattern }).length > 0;

it("has the five tabs in order", async () => {
  render(<SettingsPage run={run} />);
  const tabs = await screen.findAllByRole("tab");
  expect(tabs.map((tab) => tab.textContent)).toEqual([...TABS]);
  expect(TABS).toEqual(["Basics", "Keys & overlay", "Sound", "Games", "Advanced"]);
});

it("keeps each control on its own tab", async () => {
  render(<SettingsPage run={run} />);
  await screen.findAllByRole("tab");
  for (const [name, patterns] of Object.entries(where)) {
    fireEvent.click(screen.getByRole("tab", { name }));
    for (const pattern of patterns) expect(has(pattern), `${pattern} on ${name}`).toBe(true);
  }
});

it("a control is not shown on a tab that is not its own", async () => {
  render(<SettingsPage run={run} />);
  await screen.findAllByRole("tab");
  expect(has(/Start with Windows/i)).toBe(true);
  expect(has(/Encoder/)).toBe(false);
  fireEvent.click(screen.getByRole("tab", { name: "Advanced" }));
  expect(has(/Start with Windows/i)).toBe(false);
  expect(has(/Limit the space/i)).toBe(false);
  expect(has(/Remove background noise/i)).toBe(false);
  fireEvent.click(screen.getByRole("tab", { name: "Games" }));
  expect(has(/Add hotkey/i)).toBe(false);
  expect(has(/Encoder/)).toBe(false);
  fireEvent.click(screen.getByRole("tab", { name: "Keys & overlay" }));
  expect(has(/Never record/i)).toBe(false);
});

const folder = () => screen.getByLabelText(/Clip folder/) as HTMLInputElement;

it("Browse fills the clip folder, and a cancel leaves it", async () => {
  const pick = vi.spyOn(api, "pickFolder").mockResolvedValue("E:\\Clips");
  render(<SettingsPage run={run} />);
  await screen.findAllByRole("tab");
  const before = folder().value;
  fireEvent.click(screen.getByRole("button", { name: "Browse" }));
  await waitFor(() => expect(folder().value).toBe("E:\\Clips"));
  expect(pick).toHaveBeenCalledWith(before);
  pick.mockResolvedValue(null);
  fireEvent.click(screen.getByRole("button", { name: "Browse" }));
  await waitFor(() => expect(pick).toHaveBeenCalledTimes(2));
  expect(folder().value).toBe("E:\\Clips");
});

it("adds a game from the programs running now", async () => {
  const config = await api.settings();
  config.profiles = [{ name: "chrome", matcher: { FileName: "chrome.exe" }, overrides: {
    replay_seconds: null, frames_per_second: null, bitrate_bits_per_second: null, microphone: null,
    system_audio: null, output_height: null, hide_overlay: false } }];
  await api.saveSettings(config);
  const ask = vi.spyOn(api, "runningPrograms").mockResolvedValue(["game.exe", "chrome.exe"]);
  render(<SettingsPage openAt="Games" run={run} />);
  const group = await screen.findByRole("group", { name: "Running now" });
  await waitFor(() => expect(group.querySelectorAll("button").length).toBe(1));
  expect(screen.queryByRole("button", { name: "chrome.exe" })).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "game.exe" }));
  expect((screen.getAllByLabelText(/Program \(file/)[1] as HTMLInputElement).value).toBe("game.exe");
  expect((screen.getAllByLabelText("Name")[1] as HTMLInputElement).value).toBe("game");
  fireEvent.click(screen.getByRole("button", { name: "Look again" }));
  await waitFor(() => expect(ask).toHaveBeenCalledTimes(2));
  fireEvent.click(screen.getByRole("button", { name: "Type a name instead" }));
  expect(screen.getAllByLabelText("Name")).toHaveLength(3);
});

it("says so when no other program has a window", async () => {
  vi.spyOn(api, "runningPrograms").mockResolvedValue([]);
  render(<SettingsPage openAt="Games" run={run} />);
  expect(await screen.findByText("No other program has a window open.")).toBeTruthy();
});

it("shows the restart note only when saving restarts the buffer", async () => {
  const note = "Saving these changes restarts the buffer, so the replay starts over.";
  render(<SettingsPage run={run} />);
  const keep = (await screen.findByLabelText(/Keep the last/)) as HTMLInputElement;
  expect(screen.queryByText(note)).toBeNull();
  const old = keep.value;
  fireEvent.change(keep, { target: { value: "45" } });
  expect(screen.getByText(note)).toBeTruthy();
  fireEvent.change(keep, { target: { value: old } });
  expect(screen.queryByText(note)).toBeNull();
  fireEvent.click(screen.getByRole("tab", { name: "Keys & overlay" }));
  fireEvent.click(screen.getByRole("checkbox", { name: /on top of the game/ }));
  expect(screen.queryByText(note)).toBeNull();
});

it("says every running program has a profile when all of them do", async () => {
  const config = await api.settings();
  const profile = { name: "game", matcher: { FileName: "game.exe" }, overrides: {
    replay_seconds: null, frames_per_second: null, bitrate_bits_per_second: null, microphone: null,
    system_audio: null, output_height: null, hide_overlay: false } };
  vi.spyOn(api, "settings").mockResolvedValue({ ...config, profiles: [profile] });
  vi.spyOn(api, "runningPrograms").mockResolvedValue(["game.exe"]);
  render(<SettingsPage openAt="Games" run={run} />);
  expect(await screen.findByText("Every program with a window open already has a profile.")).toBeTruthy();
  expect(screen.getByRole("group", { name: "Running now" })).toBeTruthy();
});

it("keeps a noise measurement that finishes after leaving the Sound tab", async () => {
  let done: (db: number) => void = () => undefined;
  vi.spyOn(api, "measureNoise").mockReturnValue(new Promise<number>((resolve) => { done = resolve; }));
  render(<SettingsPage openAt="Sound" run={run} />);
  fireEvent.click(await screen.findByRole("button", { name: "Measure my room" }));
  fireEvent.click(screen.getByRole("tab", { name: "Basics" }));
  fireEvent.change(screen.getByLabelText(/Keep the last/), { target: { value: "45" } });
  await act(async () => { done(-50); });
  expect((screen.getByLabelText(/Keep the last/) as HTMLInputElement).value).toBe("45");
  fireEvent.click(screen.getByRole("tab", { name: "Sound" }));
  expect((screen.getByLabelText(/Silence the mic/) as HTMLInputElement).checked).toBe(true);
  expect(screen.getByText(/Opens at -50 dB/)).toBeTruthy();
});

it("without the Voice clipping add-on, Keys & overlay says so and has no phrase fields", async () => {
  vi.spyOn(api, "addons").mockResolvedValue({ voice: { installed: false, version: null, current: false } });
  render(<SettingsPage run={run} openAt="Keys & overlay" />);
  expect(await screen.findByText("Voice clipping is an add-on. Install it on the Add-ons page.")).toBeTruthy();
  expect(screen.queryByRole("group", { name: "Voice clipping" })).toBeNull();
  expect(screen.queryByLabelText(/Listen for voice clip phrases/)).toBeNull();
});

it("shows neither the note nor the phrases until the add-on state is known", async () => {
  let known: (v: { voice: { installed: boolean; version: string; current: boolean } }) => void = () => undefined;
  vi.spyOn(api, "addons").mockReturnValue(new Promise((done) => { known = done; }));
  render(<SettingsPage run={run} openAt="Keys & overlay" />);
  await screen.findByText("Hotkeys");
  expect(screen.queryByText("Voice clipping is an add-on. Install it on the Add-ons page.")).toBeNull();
  expect(screen.queryByLabelText(/Listen for voice clip phrases/)).toBeNull();
  await act(async () => known({ voice: { installed: true, version: "0.5.0", current: true } }));
  expect(await screen.findByLabelText(/Listen for voice clip phrases/)).toBeTruthy();
});
