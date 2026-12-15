import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, expect, it } from "vitest";
import type { Run } from "../App";
import { SettingsPage, TABS } from "./Settings";

afterEach(cleanup);

const run: Run = async (action) => (await action(), true);

const where: Record<string, RegExp[]> = {
  Basics: [/Source/i, /Keep the last/i, /Quality preset/i, /Clip folder/i, /Start with Windows/i, /Pause recording below/i, /Limit the space/i],
  "Keys & overlay": [/Keys for the panel|on top of the game/i, /Voice clipping|voice clip/i, /Add hotkey/i],
  Sound: [/Automatic/i, /Remove background noise/i, /Microphone volume/i],
  Games: [/Never record|Programs Auto Game ignores/i, /Add profile/i],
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
