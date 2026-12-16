import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { api } from "../lib/host";
import type { Run } from "../App";
import type { AddonsInfo } from "../lib/contracts";
import { AddOnsPage } from "./AddOns";

afterEach(() => { cleanup(); vi.restoreAllMocks(); });

const run: Run = async (action) => { try { await action(); return true; } catch { return false; } };
const missing: AddonsInfo = { voice: { installed: false, version: null, current: false } };
const present: AddonsInfo = { voice: { installed: true, version: "0.10.0", current: true } };

function setup(addons: AddonsInfo = missing, voiceError: string | null = null) {
  const spy = { add: vi.spyOn(api, "addons").mockResolvedValue(addons) };
  vi.spyOn(api, "version").mockResolvedValue("0.10.0");
  const save = vi.spyOn(api, "saveSettings").mockResolvedValue();
  render(<AddOnsPage run={run} voiceError={voiceError} />);
  return { ...spy, save };
}

it("shows three cards, the intro and the measured costs", async () => {
  setup();
  for (const name of ["Overlay", "Mic clean-up", "Voice clipping"]) expect(await screen.findByRole("heading", { name })).toBeTruthy();
  expect(screen.getByText("Overlay and Mic clean-up are part of Naddle. Voice clipping is a download: Naddle fetches it from GitHub only when you press Install.")).toBeTruthy();
  expect(screen.getAllByText("Cost when on: not measured yet.")).toHaveLength(1);
  const vm = "a VM with 8 cores of an Intel Xeon E5-2697 v3 and 8 GB";
  expect(screen.getByText(`Cost when on: under 1 MB memory and under 1% CPU, measured on ${vm}.`)).toBeTruthy();
  expect(screen.getByText(`Cost when on: 11 MB memory and 0.4% CPU, measured on ${vm}.`)).toBeTruthy();
});

it("saves the Overlay and Mic clean-up switches with everything else as read", async () => {
  const { save } = setup();
  const before = await api.settings();
  fireEvent.click(await screen.findByRole("switch", { name: "Overlay on" }));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  expect(save.mock.calls[0][0]).toEqual({ ...before, overlay: { ...before.overlay, enabled: !before.overlay.enabled } });
  fireEvent.click(screen.getByRole("switch", { name: "Mic clean-up on" }));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(2));
  const sent = save.mock.calls[1][0];
  expect(sent.defaults.voice.noise_suppression).toBe(!before.defaults.voice.noise_suppression);
  expect({ ...sent, defaults: before.defaults }).toEqual({ ...before, defaults: before.defaults });
});

it("installs, then turns Voice clipping on and shows the switch", async () => {
  const { save, add } = setup();
  const before = await api.settings();
  const install = vi.spyOn(api, "installAddon").mockImplementation(async (_n, onProgress) => {
    onProgress(0.5);
    add.mockResolvedValue(present);
  });
  expect(await screen.findByText("Download size: not measured yet. Version 0.10.0.")).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: "Install" }));
  await screen.findByRole("button", { name: "Remove" });
  expect(install).toHaveBeenCalledWith("voice", expect.any(Function));
  expect(save).toHaveBeenCalledTimes(1);
  expect(save.mock.calls[0][0].voice_clip).toEqual({ ...before.voice_clip, enabled: true });
  expect((screen.getByRole("switch", { name: "Voice clipping on" }) as HTMLInputElement).checked).toBe(true);
  expect(screen.getByText("Its phrases are in Settings, Keys & overlay.")).toBeTruthy();
});

it("shows a failed install and changes nothing", async () => {
  const { save } = setup();
  vi.spyOn(api, "installAddon").mockRejectedValue("The file does not match its checksum");
  fireEvent.click(await screen.findByRole("button", { name: "Install" }));
  expect((await screen.findByRole("alert")).textContent).toContain("does not match its checksum");
  expect(save).not.toHaveBeenCalled();
  expect(screen.getByRole("button", { name: "Install" })).toBeTruthy();
});

it("removes: turns it off first, keeps the phrases, then deletes the file", async () => {
  const { save, add } = setup(present);
  const before = await api.settings();
  const order: string[] = [];
  save.mockImplementation(async () => { order.push("save"); });
  const remove = vi.spyOn(api, "removeAddon").mockImplementation(async () => { order.push("remove"); add.mockResolvedValue(missing); });
  fireEvent.click(await screen.findByRole("button", { name: "Remove" }));
  await screen.findByRole("button", { name: "Install" });
  expect(remove).toHaveBeenCalledWith("voice");
  expect(order).toEqual(["save", "remove"]);
  expect(save.mock.calls[0][0].voice_clip).toEqual({ ...before.voice_clip, enabled: false });
});

it("shows why a remove failed", async () => {
  setup(present);
  vi.spyOn(api, "removeAddon").mockRejectedValue("Voice clipping is still running. Try Remove again in a moment.");
  fireEvent.click(await screen.findByRole("button", { name: "Remove" }));
  expect((await screen.findByRole("alert")).textContent).toContain("still running");
});

it("offers Install again and no switch for another version", async () => {
  setup({ voice: { installed: true, version: "0.9.0", current: false } });
  expect(await screen.findByText("This copy is from another version of Naddle, so it does not run.")).toBeTruthy();
  expect(screen.getByRole("button", { name: "Install again" })).toBeTruthy();
  expect(screen.getByRole("button", { name: "Remove" })).toBeTruthy();
  expect(screen.queryByRole("switch", { name: "Voice clipping on" })).toBeNull();
});

it("shows the recorder's Voice clipping message", async () => {
  setup(missing, "Voice clipping is not installed. Install it on the Add-ons page.");
  expect(await screen.findByText("Voice clipping is not installed. Install it on the Add-ons page.")).toBeTruthy();
});

it("puts focus on the Voice clipping heading after Install and after Remove", async () => {
  const { add } = setup();
  vi.spyOn(api, "installAddon").mockImplementation(async () => { add.mockResolvedValue(present); });
  fireEvent.click(await screen.findByRole("button", { name: "Install" }));
  await screen.findByRole("button", { name: "Remove" });
  const heading = screen.getByRole("heading", { name: "Voice clipping" });
  await waitFor(() => expect(document.activeElement).toBe(heading));
  (heading as HTMLElement).blur();
  vi.spyOn(api, "removeAddon").mockImplementation(async () => { add.mockResolvedValue(missing); });
  fireEvent.click(screen.getByRole("button", { name: "Remove" }));
  await screen.findByRole("button", { name: "Install" });
  await waitFor(() => expect(document.activeElement).toBe(heading));
});

it("refreshes the state when the save after an install fails", async () => {
  const { add, save } = setup();
  vi.spyOn(api, "installAddon").mockImplementation(async () => { add.mockResolvedValue(present); });
  save.mockRejectedValue("disk full");
  fireEvent.click(await screen.findByRole("button", { name: "Install" }));
  expect((await screen.findByRole("alert")).textContent).toContain("disk full");
  expect(await screen.findByRole("button", { name: "Remove" })).toBeTruthy();
});

it("hides the download line until the version is known", async () => {
  setup();
  vi.spyOn(api, "version").mockRejectedValue("no");
  cleanup();
  render(<AddOnsPage run={run} voiceError={null} />);
  await screen.findByRole("button", { name: "Install" });
  expect(screen.queryByText(/Version null/)).toBeNull();
  expect(screen.queryByText(/Download size/)).toBeNull();
});
