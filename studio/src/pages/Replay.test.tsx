import { cleanup, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it } from "vitest";
import { api } from "../lib/host";
import { Replay } from "./Replay";

afterEach(cleanup);

async function page(withKey: boolean) {
  const snapshot = await api.status();
  if (!withKey) snapshot.hotkeys = snapshot.hotkeys.filter((b) => b.action !== "ToggleRecording");
  render(<Replay snapshot={snapshot} clips={[]} run={async () => true} show={() => {}} />);
}

describe("replay page hotkeys", () => {
  it("names the key for a long recording", async () => {
    await page(true);
    expect(screen.getByText(/Ctrl\+Shift\+F11 starts or stops a long recording/)).toBeTruthy();
    expect(screen.queryByText("Set a key for long recordings in Settings.")).toBeNull();
  });

  it("points to Settings when no key is bound", async () => {
    await page(false);
    expect(screen.getByText("Set a key for long recordings in Settings.")).toBeTruthy();
  });
});
