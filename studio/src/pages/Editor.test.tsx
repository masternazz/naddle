import { cleanup, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import { afterEach, beforeAll, describe, expect, it, vi } from "vitest";
import { App } from "../App";
import type { Clip } from "../lib/contracts";
import { api } from "../lib/host";
import { Editor } from "./Editor";

beforeAll(() => {
  // jsdom has no canvas and no media playback.
  HTMLCanvasElement.prototype.getContext = (() => null) as never;
  HTMLMediaElement.prototype.play = (() => Promise.resolve()) as never;
  HTMLMediaElement.prototype.pause = () => undefined;
  HTMLMediaElement.prototype.load = () => undefined;
});
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

const clip: Clip = { path: "C:\\v\\clip-0.mp4", name: "Deadlock clip 1", game: "Deadlock", bytes: 1, modifiedMs: 0, favorite: false, trashed: false, lengthMs: null, editedFrom: null };
const run = vi.fn(async (action: () => Promise<unknown>) => (await action(), true));

async function open() {
  render(<Editor clip={clip} run={run} onBack={() => undefined} onDirty={() => undefined} onShow={() => undefined} />);
  await screen.findByRole("group", { name: "Game" });
}
const row = (name: string) => within(screen.getByRole("group", { name }));
const save = () => fireEvent.click(screen.getByRole("button", { name: "Save as a new clip" }));

describe("editor", () => {
  it("scrubs while the ruler is dragged, and only while it is held", async () => {
    await open();
    const ruler = document.querySelector(".ruler") as HTMLElement;
    // jsdom: the timeline is 200 px wide for the 94.3 s demo clip, starting at x = 0.
    fireEvent.pointerDown(ruler, { clientX: 20, pointerId: 1 });
    fireEvent.pointerMove(ruler, { clientX: 50, pointerId: 1 });
    expect(screen.getByText("0:23.6 / 1:34.3")).toBeTruthy();
    fireEvent.pointerUp(ruler, { pointerId: 1 });
    fireEvent.pointerMove(ruler, { clientX: 150, pointerId: 1 });
    expect(screen.getByText("0:23.6 / 1:34.3")).toBeTruthy();
  });
  it("starts from the clip's own settings and sends mute, mix and volume in the export request", async () => {
    const send = vi.spyOn(api, "exportEdit").mockResolvedValue("C:\\v\\clip-0 edit.mp4");
    await open();
    expect(row("Microphone").getByRole("button", { name: "In mix" }).getAttribute("aria-pressed")).toBe("false");
    expect(row("Voice chat").getByRole("slider", { name: /Volume/ })).toHaveProperty("value", "120");

    fireEvent.click(row("Voice chat").getByRole("button", { name: "Mute" }));
    fireEvent.click(row("Microphone").getByRole("button", { name: "In mix" }));
    fireEvent.click(row("Microphone").getByRole("button", { name: "Clean up voice" }));
    fireEvent.change(row("Game").getByRole("slider", { name: /Volume/ }), { target: { value: "150" } });
    expect(screen.getByText("Left out of the new clip.")).toBeTruthy();
    save();

    await screen.findByRole("button", { name: "Show clip" });
    expect(send.mock.calls[0][0]).toBe(clip.path);
    expect(send.mock.calls[0][1]).toEqual({
      keep: [{ start: 0, end: 94.3 }],
      tracks: [
        { volume_percent: 150, in_mix: true, muted: false, clean_voice: false, mono: false, balance: 0 },
        { volume_percent: 120, in_mix: true, muted: true, clean_voice: false, mono: false, balance: 0 },
        { volume_percent: 100, in_mix: true, muted: false, clean_voice: true, mono: false, balance: 0 },
      ],
      output: "Copy",
    });
    // What to do next.
    const copy = vi.spyOn(api, "copy").mockResolvedValue();
    fireEvent.click(screen.getByRole("button", { name: "Copy" }));
    await waitFor(() => expect(copy).toHaveBeenCalledWith("C:\\v\\clip-0 edit.mp4"));
    fireEvent.click(screen.getByRole("button", { name: "Keep editing" }));
    expect(screen.queryByRole("button", { name: "Show clip" })).toBeNull();
  });

  it("sends mono and balance for each track, and notes a clip with one sound track", async () => {
    const send = vi.spyOn(api, "exportEdit").mockResolvedValue("x.mp4");
    await open();
    expect(screen.queryByText(/one sound track/)).toBeNull();
    const mono = row("Microphone").getByRole("combobox", { name: "Microphone stereo or mono" }) as HTMLSelectElement;
    expect(mono.value).toBe("stereo");
    fireEvent.change(mono, { target: { value: "mono" } });
    const balance = row("Game").getByRole("slider", { name: /Balance/ });
    expect(balance).toHaveProperty("value", "0");
    expect(row("Game").getByText("Centre")).toBeTruthy();
    fireEvent.change(balance, { target: { value: "-40" } });
    expect(row("Game").getByText("Left 40")).toBeTruthy();
    save();
    await screen.findByRole("button", { name: "Show clip" });
    const tracks = send.mock.calls[0][1].tracks;
    expect(tracks[0]).toMatchObject({ mono: false, balance: -40 });
    expect(tracks[2]).toMatchObject({ mono: true, balance: 0 });

    cleanup();
    vi.spyOn(api, "clipDetails").mockResolvedValue({ seconds: 10, keyframes: [0], has_mix: false, tracks: [{ name: "Sound", in_mix: true, volume_percent: 100 }] });
    render(<Editor clip={clip} run={run} onBack={() => undefined} onDirty={() => undefined} onShow={() => undefined} />);
    await screen.findByRole("group", { name: "Sound" });
    expect(screen.getByText(/one sound track, so these change all of its sound/)).toBeTruthy();
  });

  it("sends a sharing export with a size, shape and height, and shows the crop", async () => {
    const send = vi.spyOn(api, "exportEdit").mockResolvedValue("x.mp4");
    await open();
    fireEvent.click(screen.getByRole("radio", { name: "Smaller file for sharing" }));
    expect(screen.getByText(/Discord's free limit/)).toBeTruthy();
    expect(screen.getByLabelText("Biggest file (MB)")).toHaveProperty("value", "20");
    fireEvent.click(screen.getByRole("button", { name: "Vertical 9:16" }));
    expect(screen.getByTestId("crop")).toBeTruthy();
    fireEvent.change(screen.getByLabelText("Centre of the crop"), { target: { value: "30" } });
    fireEvent.change(screen.getByLabelText("Height"), { target: { value: "720" } });
    fireEvent.change(screen.getByLabelText("Biggest file (MB)"), { target: { value: "8" } });
    save();
    await screen.findByRole("button", { name: "Show clip" });
    expect(send.mock.calls[0][1].output).toEqual({ Share: { height: 720, shape: { Vertical: { center_percent: 30 } }, max_megabytes: 8 } });
  });

  it("will not save a sharing export without a valid size", async () => {
    await open();
    fireEvent.click(screen.getByRole("radio", { name: "Smaller file for sharing" }));
    fireEvent.change(screen.getByLabelText("Biggest file (MB)"), { target: { value: "lots" } });
    expect(screen.getByRole("button", { name: "Save as a new clip" })).toHaveProperty("disabled", true);
  });

  it("treats an empty size as no limit and blocks only invalid text", async () => {
    const send = vi.spyOn(api, "exportEdit").mockResolvedValue("x.mp4");
    await open();
    fireEvent.click(screen.getByRole("radio", { name: "Smaller file for sharing" }));
    fireEvent.change(screen.getByLabelText("Biggest file (MB)"), { target: { value: "" } });
    expect(screen.getByText(/Leave empty for no limit/)).toBeTruthy();
    save();
    await screen.findByRole("button", { name: "Show clip" });
    expect(send.mock.calls[0][1].output).toEqual({ Share: { height: 1080, shape: "Original", max_megabytes: null } });
  });

  it("keeps the editor keys working while a button has focus", async () => {
    await open();
    fireEvent.click(screen.getByRole("button", { name: "Marker at 0:12" }));
    const split = screen.getByRole("button", { name: "Split" });
    fireEvent.click(split);
    split.focus();
    expect(screen.getAllByRole("slider", { name: /of part/ })).toHaveLength(4);
    fireEvent.keyDown(split, { key: "Delete" }); // removes the part under the playhead
    expect(screen.getAllByRole("slider", { name: /of part/ })).toHaveLength(2);
  });

  it("undoes channel changes too, and a slider drag is one step", async () => {
    await open();
    const volume = row("Game").getByRole("slider", { name: /Volume/ });
    fireEvent.change(volume, { target: { value: "120" } });
    fireEvent.change(volume, { target: { value: "140" } });
    fireEvent.pointerUp(volume);
    fireEvent.click(row("Game").getByRole("button", { name: "Mute" }));
    fireEvent.click(screen.getByRole("button", { name: "Undo" }));
    expect(row("Game").getByRole("button", { name: "Mute" }).getAttribute("aria-pressed")).toBe("false");
    fireEvent.click(screen.getByRole("button", { name: "Undo" }));
    expect(row("Game").getByRole("slider", { name: /Volume/ })).toHaveProperty("value", "100");
    expect(screen.getByRole("button", { name: "Undo" })).toHaveProperty("disabled", true);
    fireEvent.click(screen.getByRole("button", { name: "Redo" }));
    expect(row("Game").getByRole("slider", { name: /Volume/ })).toHaveProperty("value", "140");
  });

  it("cuts: split at a marker, remove the part under the playhead, undo; ends move with the keyboard", async () => {
    const send = vi.spyOn(api, "exportEdit").mockResolvedValue("x.mp4");
    await open();
    fireEvent.click(screen.getByRole("button", { name: "Marker at 0:12" }));
    fireEvent.click(screen.getByRole("button", { name: "Split" }));
    expect(screen.getAllByRole("slider", { name: /of part/ })).toHaveLength(4);
    fireEvent.click(screen.getByRole("button", { name: "Remove part" }));
    fireEvent.keyDown(screen.getByRole("slider", { name: "End of part 1" }), { key: "ArrowLeft" });
    fireEvent.keyDown(screen.getByRole("slider", { name: "End of part 1" }), { key: "ArrowLeft", shiftKey: true });
    save();
    await screen.findByRole("button", { name: "Show clip" });
    expect(send.mock.calls[0][1].keep).toEqual([{ start: 0, end: 10.9 }]);

    fireEvent.click(screen.getByRole("button", { name: "Keep editing" }));
    for (let i = 0; i < 4; i++) fireEvent.click(screen.getByRole("button", { name: "Undo" }));
    expect(screen.getAllByRole("slider", { name: /of part/ })).toHaveLength(2);
  });

  it("draws the thin line where a full quality copy really starts, and not for an exact sharing export", async () => {
    const { container } = render(<Editor clip={clip} run={run} onBack={() => undefined} onDirty={() => undefined} onShow={() => undefined} />);
    await screen.findByRole("group", { name: "Game" });
    const click = (name: string) => fireEvent.click(screen.getByRole("button", { name }));
    click("Marker at 0:12");
    click("Split");
    click("Marker at 0:47");
    click("Split");
    click("Marker at 0:12");
    click("Remove part"); // 0:12 to 0:47 goes; the part after it starts at 47, between the keyframes at 46 and 48
    expect(container.querySelectorAll(".early")).toHaveLength(1);
    fireEvent.click(screen.getByRole("radio", { name: "Smaller file for sharing" }));
    expect(container.querySelectorAll(".early")).toHaveLength(0);
  });

  it("says in words that saving failed and keeps the edits", async () => {
    vi.spyOn(api, "exportEdit").mockRejectedValue("Not enough disk space.");
    await open();
    fireEvent.click(row("Game").getByRole("button", { name: "Mute" }));
    save();
    expect((await screen.findByRole("alert")).textContent).toContain("Not enough disk space.");
    expect(row("Game").getByRole("button", { name: "Mute" }).getAttribute("aria-pressed")).toBe("true");
  });

  it("says why there is no preview", async () => {
    vi.spyOn(api, "trackPreview").mockRejectedValue("There is not enough free space on the disk for a preview.");
    await open();
    expect((await screen.findAllByText(/still saved. There is not enough free space/)).length).toBeGreaterThan(0);
  });

  it("shows progress and cancels", async () => {
    let finish: (e: Error) => void = () => undefined;
    vi.spyOn(api, "exportEdit").mockImplementation((_p, _r, onProgress) => {
      onProgress(0.4);
      return new Promise((_ok, fail) => (finish = fail));
    });
    const stop = vi.spyOn(api, "cancelEdit").mockResolvedValue();
    await open();
    save();
    await screen.findByText("Saving… 40%");
    fireEvent.click(screen.getByRole("button", { name: "Cancel" }));
    expect(stop).toHaveBeenCalled();
    finish(new Error("cancelled"));
    expect((await screen.findByRole("alert")).textContent).toContain("No clip was made");
  });

  it("empties the preview files when it closes", async () => {
    const close = vi.spyOn(api, "closeEditor");
    await open();
    cleanup();
    expect(close).toHaveBeenCalled();
  });
});

describe("leaving the editor", () => {
  async function editFirstClip() {
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    fireEvent.click(await screen.findByRole("button", { name: /^clip 1/ }));
    fireEvent.click(await screen.findByRole("button", { name: "Edit" }));
    await screen.findByRole("group", { name: "Game" });
  }

  it("goes straight back when nothing changed", async () => {
    await editFirstClip();
    fireEvent.click(screen.getByRole("button", { name: "Back to Library" }));
    await screen.findByRole("heading", { name: "Library" });
  });

  it("Show clip opens the new clip in the Library", async () => {
    const clips = await api.clips();
    vi.spyOn(api, "exportEdit").mockResolvedValue(clips[1].path);
    await editFirstClip();
    fireEvent.click(row("Game").getByRole("button", { name: "Mute" }));
    save();
    fireEvent.click(await screen.findByRole("button", { name: "Show clip" }));
    await screen.findByRole("region", { name: clips[1].name });
  });

  it("asks first when there are unsaved edits, from Back and from the side menu", async () => {
    await editFirstClip();
    fireEvent.click(row("Game").getByRole("button", { name: "Mute" }));
    fireEvent.click(screen.getByRole("button", { name: "Back to Library" }));
    expect(screen.getByRole("alertdialog", { name: "Leave without saving?" })).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Keep editing" }));
    expect(screen.queryByRole("alertdialog")).toBeNull();
    expect(row("Game").getByRole("button", { name: "Mute" }).getAttribute("aria-pressed")).toBe("true");

    fireEvent.click(screen.getByRole("button", { name: "Settings" }));
    expect(screen.getByRole("alertdialog")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Leave" }));
    await screen.findByRole("tab", { name: "General" });
  });

  it("does not ask after the edits are saved", async () => {
    vi.spyOn(api, "exportEdit").mockResolvedValue("x.mp4");
    await editFirstClip();
    fireEvent.click(row("Game").getByRole("button", { name: "Mute" }));
    save();
    await screen.findByRole("button", { name: "Show clip" });
    fireEvent.click(screen.getByRole("button", { name: "Back to Library" }));
    await screen.findByRole("heading", { name: "Library" });
  });
});
