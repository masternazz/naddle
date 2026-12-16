import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import type { Run } from "../../App";
import { api } from "../../lib/host";
import { SettingsPage } from "../Settings";

beforeEach(async () => {
  await api.installAddon("voice", () => undefined); // the phrases show only with the add-on
  const config = await api.settings();
  config.voice_clip = {
    enabled: false,
    phrases: [
      { phrase: "clip that", seconds: 30 },
      { phrase: "clip the last minute", seconds: 60 },
    ],
    auto_name: {
      enabled: true,
      max_chars: 48,
      stop_phrase: "stop",
      timeout_seconds: 8,
    },
  };
  await api.saveSettings(config);
});

afterEach(async () => {
  await api.removeAddon("voice");
  cleanup();
  vi.restoreAllMocks();
});

const run: Run = async (action) => (await action(), true);

it("voice clipping is off by default and hides phrase and naming settings until enabled", async () => {
  render(<SettingsPage openAt="Keys & overlay" run={run} />);
  const toggle = (await screen.findByRole("checkbox", { name: /Listen for voice clip phrases/ })) as HTMLInputElement;
  expect(toggle.checked).toBe(false);
  expect(screen.queryByLabelText("Voice phrase")).toBeNull();
  expect(screen.queryByRole("checkbox", { name: /Name clips with your voice/ })).toBeNull();
});

it("enabling voice clipping configures phrases, clip seconds, stop phrase, and character limit", async () => {
  const save = vi.spyOn(api, "saveSettings");
  render(<SettingsPage openAt="Keys & overlay" run={run} />);
  const toggle = await screen.findByRole("checkbox", { name: /Listen for voice clip phrases/ });
  fireEvent.click(toggle);

  const phrases = screen.getAllByLabelText("Voice phrase") as HTMLInputElement[];
  const seconds = screen.getAllByLabelText("Clip seconds") as HTMLInputElement[];
  expect(phrases.map((p) => p.value)).toEqual(["clip that", "clip the last minute"]);
  expect(seconds.map((s) => s.value)).toEqual(["30", "60"]);

  fireEvent.click(screen.getByRole("button", { name: "Add phrase" }));
  const nextPhrases = screen.getAllByLabelText("Voice phrase");
  const nextSeconds = screen.getAllByLabelText("Clip seconds");
  fireEvent.change(nextPhrases[2], { target: { value: "save five minutes" } });
  fireEvent.change(nextSeconds[2], { target: { value: "300" } });

  fireEvent.change(screen.getByLabelText("Stop phrase"), { target: { value: "done naming" } });
  fireEvent.change(screen.getByLabelText("Character limit"), { target: { value: "64" } });
  fireEvent.change(screen.getByLabelText("Listen timeout (seconds)"), { target: { value: "10" } });

  fireEvent.click(screen.getByRole("button", { name: "Save settings" }));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  expect(save.mock.calls[0][0].voice_clip).toEqual({
    enabled: true,
    phrases: [
      { phrase: "clip that", seconds: 30 },
      { phrase: "clip the last minute", seconds: 60 },
      { phrase: "save five minutes", seconds: 300 },
    ],
    auto_name: {
      enabled: true,
      max_chars: 64,
      stop_phrase: "done naming",
      timeout_seconds: 10,
    },
  });
});

it("prevents saving when a voice phrase or stop phrase is blank", async () => {
  render(<SettingsPage openAt="Keys & overlay" run={run} />);
  fireEvent.click(await screen.findByRole("checkbox", { name: /Listen for voice clip phrases/ }));

  const saveButton = screen.getByRole("button", { name: "Save settings" }) as HTMLButtonElement;
  expect(saveButton.disabled).toBe(false);

  fireEvent.click(screen.getByRole("button", { name: "Add phrase" }));
  expect(saveButton.disabled).toBe(true);

  const phrases = screen.getAllByLabelText("Voice phrase");
  fireEvent.change(phrases[2], { target: { value: "save replay" } });
  expect(saveButton.disabled).toBe(false);

  fireEvent.change(screen.getByLabelText("Stop phrase"), { target: { value: "   " } });
  expect(saveButton.disabled).toBe(true);
});

it("prevents saving with voice clipping on and no phrases", async () => {
  render(<SettingsPage openAt="Keys & overlay" run={run} />);
  fireEvent.click(await screen.findByRole("checkbox", { name: /Listen for voice clip phrases/ }));
  const saveButton = screen.getByRole("button", { name: "Save settings" }) as HTMLButtonElement;
  while (screen.queryAllByRole("button", { name: "Remove" }).length > 0) {
    fireEvent.click(screen.getAllByRole("button", { name: "Remove" })[0]);
  }
  expect(saveButton.disabled).toBe(true);
  expect(screen.getByText(/Add at least one phrase/)).toBeTruthy();
});

it("says the microphone is listened to and shows the recorder's voice problem as it changes", async () => {
  const { rerender } = render(<SettingsPage openAt="Keys & overlay" run={run} voiceClipError={null} />);
  fireEvent.click(await screen.findByRole("checkbox", { name: /Listen for voice clip phrases/ }));
  expect(screen.getByText(/Naddle listens to your microphone for these phrases/)).toBeTruthy();
  expect(screen.getByText(/No audio is kept or sent/)).toBeTruthy();
  expect(screen.queryByRole("alert")).toBeNull();

  rerender(<SettingsPage openAt="Keys & overlay" run={run} voiceClipError="Voice clipping is not listening: no microphone." />);
  expect(screen.getByRole("alert").textContent).toBe("Voice clipping is not listening: no microphone.");

  rerender(<SettingsPage openAt="Keys & overlay" run={run} voiceClipError={null} />);
  expect(screen.queryByRole("alert")).toBeNull();
});
