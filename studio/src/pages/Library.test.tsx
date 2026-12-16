import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { App, type Run } from "../App";
import { api } from "../lib/host";
import { Library } from "./Library";

// The demo clips are shared by every test in this file: only the rename test changes one, "clip 4".
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

describe("rename", () => {
  it("renames with F2 and Enter, finds the new name, and Esc leaves the name alone", async () => {
    const rename = vi.spyOn(api, "rename");
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    fireEvent.click(await screen.findByRole("button", { name: /clip 4/ }));
    fireEvent.keyDown(window, { key: "F2" });
    const field = screen.getByRole("textbox", { name: "Clip name" });
    expect(field).toHaveProperty("value", "Desktop clip 4");
    fireEvent.change(field, { target: { value: "  boss fight  " } });
    fireEvent.keyDown(field, { key: "Enter" });
    await screen.findByRole("region", { name: "boss fight" });
    expect(rename).toHaveBeenCalledWith(expect.stringContaining("clip-3.mp4"), "boss fight");

    fireEvent.click(screen.getByRole("button", { name: "Rename" }));
    fireEvent.change(screen.getByRole("textbox", { name: "Clip name" }), { target: { value: "never mind" } });
    fireEvent.keyDown(screen.getByRole("textbox", { name: "Clip name" }), { key: "Escape" });
    expect(screen.queryByRole("textbox", { name: "Clip name" })).toBeNull();
    expect(rename).toHaveBeenCalledTimes(1);

    fireEvent.change(screen.getByRole("searchbox", { name: "Search clips" }), { target: { value: "boss" } });
    expect(screen.getByRole("button", { name: /boss fight/ })).toBeTruthy();
    expect(screen.queryByRole("button", { name: /clip 1/ })).toBeNull();
  });
});

describe("edits", () => {
  it("lists an edit under its original with an Edited tag", async () => {
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    await screen.findByRole("button", { name: /best bit/ });
    const cards = [...document.querySelectorAll<HTMLElement>("[data-path]")].map((card) => card.textContent ?? "");
    const edit = cards.findIndex((text) => text.startsWith("best bit"));
    expect(cards[edit - 1]).toMatch(/^clip 1/);
    expect(cards[edit]).toContain("Edited");
  });
});

describe("sessions", () => {
  it("puts a header over each play session", async () => {
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    expect(await screen.findByRole("heading", { name: /· Deadlock · \d\d:\d\d · 2 clips$/ })).toBeTruthy();
    expect(screen.getByRole("heading", { name: /· Rocket League · \d\d:\d\d · 1 clip$/ })).toBeTruthy();
  });
});

const run: Run = async (action) => (await action(), true);
async function page(props: Partial<Parameters<typeof Library>[0]> = {}) {
  render(<Library clips={await api.clips()} run={run} onEdit={() => undefined} want={null} onWanted={() => undefined} saveKey="Ctrl+Shift+F8" onShow={() => undefined} {...props} />);
}

describe("moving around", () => {
  it("opens a clip in the editor with a double-click", async () => {
    const onEdit = vi.fn();
    await page({ onEdit });
    fireEvent.doubleClick(await screen.findByRole("button", { name: /^clip 2/ }));
    expect(onEdit.mock.calls[0][0].name).toBe("Deadlock clip 2");
  });

  it("moves between cards with the arrow keys and brings the viewer into view", async () => {
    // WebView2's Chromium returns a promise from scrollIntoView; an effect must not hand it back to React.
    const scrolled = vi.fn(() => Promise.resolve());
    Element.prototype.scrollIntoView = scrolled;
    await page();
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    expect(screen.getByRole("region", { name: "Deadlock clip 1" })).toBeTruthy();
    expect(scrolled).toHaveBeenCalled();
    fireEvent.keyDown(window, { key: "ArrowRight" });
    expect(screen.getByRole("region", { name: "Deadlock best bit" })).toBeTruthy();
    fireEvent.keyDown(window, { key: "ArrowLeft" });
    expect(screen.getByRole("region", { name: "Deadlock clip 1" })).toBeTruthy();
  });

  it("jumps to a marker when it is clicked", async () => {
    let at = -1;
    Object.defineProperty(HTMLMediaElement.prototype, "currentTime", {
      configurable: true, get: () => 0, set: (seconds: number) => void (at = seconds),
    });
    await page();
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    fireEvent.click(within(await screen.findByRole("group", { name: "Markers" })).getByRole("button", { name: "0:47" }));
    expect(at).toBe(47);
  });
});

describe("start", () => {
  it("opens on the Library when there are clips", async () => {
    render(<App />);
    await screen.findByRole("heading", { name: "Library" });
  });

  it("stays on Replay when there are none", async () => {
    vi.spyOn(api, "clips").mockResolvedValue([]);
    render(<App />);
    await screen.findByRole("heading", { name: "Health" });
    expect(screen.queryByRole("heading", { name: "Library" })).toBeNull();
  });
});

describe("picking", () => {
  it("picks with Ctrl and Shift and moves them to the trash together", async () => {
    const trash = vi.spyOn(api, "trash").mockResolvedValue();
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    fireEvent.click(screen.getByRole("button", { name: /^clip 2/ }), { ctrlKey: true });
    fireEvent.click(screen.getByRole("button", { name: /^clip 3/ }), { shiftKey: true });
    expect(screen.queryByRole("region", { name: "Deadlock clip 1" })).toBeNull();
    expect(screen.getByText("2 selected")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Move to trash" }));
    await screen.findByText("2 clips moved to the trash. You can restore them.");
    expect(trash.mock.calls.map(([path]) => path.slice(-10))).toEqual(["clip-1.mp4", "clip-2.mp4"]);
  });

  it("picks with plain clicks after Select, and says when nothing is that old", async () => {
    await page();
    fireEvent.click(screen.getByRole("button", { name: "Select" }));
    fireEvent.click(await screen.findByRole("button", { name: /^clip 2/ }));
    fireEvent.click(screen.getByRole("button", { name: /^clip 3/ }));
    expect(screen.getByText("2 selected")).toBeTruthy();
    fireEvent.change(screen.getByRole("combobox", { name: "Select clips older than, except favorites" }), { target: { value: "365" } });
    expect(screen.getByText("No clips older than a year, apart from favorites.")).toBeTruthy();
  });
});

describe("picking, fixes", () => {
  it("ends a multi-pick with an arrow key and ranges from the arrowed card", async () => {
    await page();
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    fireEvent.click(screen.getByRole("button", { name: /^clip 2/ }), { ctrlKey: true });
    fireEvent.click(screen.getByRole("button", { name: /^clip 3/ }), { ctrlKey: true });
    expect(screen.getByText("2 selected")).toBeTruthy();
    fireEvent.keyDown(window, { key: "ArrowRight" });
    expect(screen.queryByText(/selected$/)).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: /^clip 3/ }), { shiftKey: true });
    expect(screen.getByText("4 selected")).toBeTruthy();
  });

  it("drops the age note on Clear", async () => {
    await page();
    fireEvent.change(await screen.findByRole("combobox", { name: "Select clips older than, except favorites" }), { target: { value: "365" } });
    expect(screen.getByText("No clips older than a year, apart from favorites.")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: /^clip 2/ }), { ctrlKey: true });
    expect(screen.queryByText(/No clips older than/)).toBeNull();
  });

  it("moves the rest when one fails, keeps it picked and shows the error", async () => {
    const trash = vi.spyOn(api, "trash").mockImplementation(async (path) => {
      if (path.endsWith("clip-2.mp4")) throw new Error("locked");
    });
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    fireEvent.click(screen.getByRole("button", { name: /^clip 2/ }), { ctrlKey: true });
    fireEvent.click(screen.getByRole("button", { name: /^clip 3/ }), { shiftKey: true });
    fireEvent.click(screen.getByRole("button", { name: "Move to trash" }));
    await screen.findByText(/locked/);
    expect(trash).toHaveBeenCalledTimes(2);
    expect(screen.getByText("1 selected")).toBeTruthy();
  });
});

describe("cleaning up", () => {
  it("empties the trash to the Recycle Bin after saying how much", async () => {
    const list = (await api.clips()).map((clip, i) => ({ ...clip, trashed: i < 2 }));
    vi.spyOn(api, "clips").mockResolvedValue(list);
    const empty = vi.spyOn(api, "emptyTrash").mockResolvedValue();
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Trash" }));
    fireEvent.click(screen.getByRole("button", { name: "Empty trash" }));
    const ask = screen.getByRole("alertdialog", { name: "Empty the trash?" });
    expect(within(ask).getByText(/^Move 2 clips \(\d+ MB\) to the Windows Recycle Bin\?/)).toBeTruthy();
    fireEvent.click(within(ask).getByRole("button", { name: "Move to the Recycle Bin" }));
    await screen.findByText("The trash is empty. The clips are in the Windows Recycle Bin.");
    expect(empty).toHaveBeenCalled();
  });

  it("sorts the biggest first, with the game on each card", async () => {
    await page();
    fireEvent.change(screen.getByRole("combobox", { name: "Sort" }), { target: { value: "Biggest" } });
    const cards = [...document.querySelectorAll<HTMLElement>("[data-path]")].map((card) => card.textContent ?? "");
    expect(cards[0]).toContain("Desktop");
    expect(screen.queryByRole("heading", { name: /clips?$/ })).toBeNull();
  });
});

describe("empty", () => {
  it("names the real save key, or says to set one", async () => {
    await page({ clips: [], saveKey: "Alt+F5" });
    expect(screen.getByText("No clips here yet. Save a replay with Alt+F5.")).toBeTruthy();
    cleanup();
    await page({ clips: [], saveKey: null });
    expect(screen.getByText("No clips here yet. Set a save key in Settings.")).toBeTruthy();
  });
});

describe("quick trim", () => {
  it("keeps the arrow keys when a button inside it has the focus", async () => {
    await page();
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    fireEvent.click(screen.getByRole("button", { name: "Quick trim" }));
    const trim = within(await screen.findByRole("region", { name: "Quick trim" }));
    // Cancel only shows while saving, so the Save trimmed button stands in for it: any button inside Quick trim.
    const button = await trim.findByRole("button", { name: "Save trimmed" });
    button.focus();
    fireEvent.keyDown(button, { key: "ArrowRight" });
    expect(screen.getByRole("region", { name: "Deadlock clip 1" })).toBeTruthy();
  });
  it("cuts the end with the keyboard and saves a full quality copy with every track as it is", async () => {
    Object.defineProperty(HTMLMediaElement.prototype, "currentTime", { configurable: true, get: () => 0, set: () => undefined });
    const original = (await api.clips())[0].path;
    const send = vi.spyOn(api, "exportEdit").mockResolvedValue("C:\\v\\clip-0 edited.mp4");
    const trash = vi.spyOn(api, "trash").mockResolvedValue();
    const onShow = vi.fn();
    await page({ onShow });
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    expect(screen.queryByRole("region", { name: "Quick trim" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Quick trim" }));
    const trim = within(await screen.findByRole("region", { name: "Quick trim" }));
    const end = await trim.findByRole("slider", { name: "End of part 1" });
    expect(trim.getByRole("button", { name: "Save trimmed" })).toHaveProperty("disabled", true);
    fireEvent.keyDown(end, { key: "ArrowLeft", shiftKey: true });
    // The handle keeps the arrow keys: the Library does not move to the next clip.
    expect(screen.getByRole("region", { name: "Deadlock clip 1" })).toBeTruthy();
    expect(trim.getByText(/Keeping 1:33 of 1:34\. The picture is not re-encoded\. It starts right at your cut\./)).toBeTruthy();
    fireEvent.click(trim.getByRole("button", { name: "Save trimmed" }));
    await trim.findByRole("button", { name: "Show clip" });
    expect(send.mock.calls[0][0]).toBe(original);
    expect(send.mock.calls[0][1]).toEqual({
      keep: [{ start: 0, end: 93.3 }],
      tracks: [
        { volume_percent: 100, in_mix: true, muted: false, clean_voice: false, mono: false, balance: 0 },
        { volume_percent: 120, in_mix: true, muted: false, clean_voice: false, mono: false, balance: 0 },
        { volume_percent: 100, in_mix: false, muted: false, clean_voice: false, mono: false, balance: 0 },
      ],
      output: "Copy",
    });
    fireEvent.click(trim.getByRole("button", { name: "Move the original to trash" }));
    await vi.waitFor(() => expect(onShow).toHaveBeenCalledWith("C:\\v\\clip-0 edited.mp4"));
    expect(trash).toHaveBeenCalledWith(original);
  });
});
