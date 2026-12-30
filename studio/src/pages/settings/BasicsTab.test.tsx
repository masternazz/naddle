import { cleanup, render, screen } from "@testing-library/react";
import { afterEach, expect, it } from "vitest";
import type { Display } from "../../lib/contracts";
import { api } from "../../lib/host";
import { BasicsTab, displayLabel } from "./BasicsTab";

afterEach(cleanup);

const displays: Display[] = [
  { id: "display:\\\\.\\DISPLAY1", name: "LG UltraGear", width: 2560, height: 1440, primary: true },
  { id: "display:\\\\.\\DISPLAY2", name: "Dell U2723QE", width: 3840, height: 2160, primary: false },
  { id: "display:\\\\.\\DISPLAY3", name: "   ", width: 1920, height: 1080, primary: false },
];

it("formats monitor labels with friendly names and falls back to resolution when unnamed", () => {
  expect(displayLabel(displays[0], 0)).toBe("Screen 1: LG UltraGear (2560×1440, main)");
  expect(displayLabel(displays[1], 1)).toBe("Screen 2: Dell U2723QE (3840×2160)");
  expect(displayLabel(displays[2], 2)).toBe("Screen 3: 1920×1080");
});

it("lists monitor names in the Source selector", async () => {
  const config = await api.settings();
  render(<BasicsTab draft={config} setDraft={() => {}} displays={displays} />);

  expect(screen.getByRole("option", { name: "Screen 1: LG UltraGear (2560×1440, main)" })).toBeTruthy();
  expect(screen.getByRole("option", { name: "Screen 2: Dell U2723QE (3840×2160)" })).toBeTruthy();
  expect(screen.getByRole("option", { name: "Screen 3: 1920×1080" })).toBeTruthy();
});
