import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import type { Run } from "../../App";
import { api } from "../../lib/host";
import { suggestChannels } from "../../lib/channels";
import { SettingsPage } from "../Settings";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

const run: Run = async (action) => (await action(), true);
const tick = (name: RegExp) => fireEvent.click(screen.getByRole("checkbox", { name }));

it("the overlay is off until it is switched on, and its panel has no key until then", async () => {
  const config = await api.settings();
  config.defaults.channels = suggestChannels([]).channels;
  await api.saveSettings(config);
  const save = vi.spyOn(api, "saveSettings");
  render(<SettingsPage openAt="Keys & overlay" run={run} />);
  const on = (await screen.findByRole("checkbox", { name: /on top of the game/ })) as HTMLInputElement;
  expect(on.checked).toBe(false);
  expect(screen.getByText(/not been tested with any anti-cheat/)).toBeTruthy();
  expect(screen.queryByLabelText("Corner")).toBeNull();

  fireEvent.click(on);
  expect(screen.getByText(/not over exclusive full screen/)).toBeTruthy();
  expect(screen.getByText(/While you record a whole screen it stays hidden/)).toBeTruthy();
  tick(/Show a dot/);
  fireEvent.change(screen.getByLabelText("Corner"), { target: { value: "BottomLeft" } });
  expect(screen.queryByLabelText("Keys for the panel")).toBeNull();
  tick(/Open a panel with a key/);
  const keys = screen.getByLabelText("Keys for the panel") as HTMLInputElement;
  expect(keys.value).toBe("Ctrl+Shift+F7");
  fireEvent.keyDown(keys, { code: "KeyP", altKey: true });

  // The panel itself changed a volume while this page was open.
  config.defaults.channels[0].volume_percent = 60;
  await api.saveSettings(config);
  save.mockClear();
  fireEvent.click(screen.getByRole("button", { name: "Save settings" }));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  const saved = save.mock.calls[0][0];
  expect(saved.overlay).toEqual({ enabled: true, dot: false, messages: true, corner: "BottomLeft", panel_hotkey: "Alt+P" });
  expect(saved.defaults.channels[0].volume_percent).toBe(60);
  await waitFor(() => expect((screen.getByRole("button", { name: "Save settings" }) as HTMLButtonElement).disabled).toBe(true));
});

it("the panel's suggested key is one no hotkey of Naddle uses", async () => {
  const config = await api.settings();
  config.hotkeys = [{ keys: "Ctrl+Shift+F7", action: "Marker" }];
  config.overlay = { ...config.overlay, enabled: false, panel_hotkey: null };
  await api.saveSettings(config);
  render(<SettingsPage openAt="Keys & overlay" run={run} />);
  fireEvent.click(await screen.findByRole("checkbox", { name: /on top of the game/ }));
  tick(/Open a panel with a key/);
  expect((screen.getByLabelText("Keys for the panel") as HTMLInputElement).value).toBe("Ctrl+Shift+F11");
});

it("a profile can switch the overlay off for its game", async () => {
  const config = await api.settings();
  config.overlay.enabled = true;
  await api.saveSettings(config);
  const save = vi.spyOn(api, "saveSettings");
  render(<SettingsPage openAt="Games" run={run} />);
  fireEvent.click(await screen.findByRole("button", { name: "Type a name instead" }));
  fireEvent.change(screen.getByLabelText("Name"), { target: { value: "Game" } });
  fireEvent.change(screen.getByLabelText(/Program \(file/), { target: { value: "game.exe" } });
  tick(/on-screen overlay/);
  fireEvent.click(screen.getByRole("button", { name: "Save settings" }));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  expect(save.mock.calls[0][0].profiles[0].overrides.hide_overlay).toBe(true);
});
