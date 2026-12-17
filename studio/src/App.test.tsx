import { cleanup, fireEvent, within, render, screen, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { App } from "./App";
import { api } from "./lib/host";
import { canSave, clock, size } from "./lib/format";
import { filterClips } from "./pages/Library";
import { Replay } from "./pages/Replay";

afterEach(cleanup);
const run = async () => true;

describe("replay screen", () => {
  it("does not offer a save while the recorder is not running", () => {
    render(<Replay snapshot={{ status: null, replaySeconds: 30, hotkeys: [] }} clips={[]} run={run} show={() => {}} />);
    expect(screen.getByRole("heading", { name: "Recorder is not running" })).toBeTruthy();
    expect(screen.queryByRole("button", { name: "Save replay" })).toBeNull();
    expect(screen.getByRole("button", { name: "Start recorder" })).toBeTruthy();
  });

  it("disables saving when paused for disk space and says why", async () => {
    const { status } = await api.status();
    render(
      <Replay snapshot={{ status: { ...status!, phase: "StoragePaused" }, replaySeconds: 60, hotkeys: [] }} clips={[]} run={run}
        show={() => {}} />,
    );
    expect(screen.getByRole("button", { name: "Save replay" })).toHaveProperty("disabled", true);
    expect(screen.getByText(/No clips are deleted/)).toBeTruthy();
  });

  it("never offers a clip longer than the buffer", async () => {
    const { status } = await api.status();
    render(<Replay snapshot={{ status, replaySeconds: 45, hotkeys: [] }} clips={[]} run={run} show={() => {}} />);
    const lengths = screen.getAllByRole("radio").map((r) => r.closest("label")!.textContent);
    expect(lengths).toEqual(["0:15", "0:30", "0:45"]);
  });

  it("saves the chosen length", async () => {
    const save = vi.spyOn(api, "saveReplay");
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Replay" }));
    fireEvent.click(await screen.findByRole("radio", { name: "1:00" }));
    fireEvent.click(screen.getByRole("button", { name: "Save replay" }));
    await screen.findByText("Saved the last 1:00.");
    expect(save).toHaveBeenCalledWith(60);
  });
});

describe("session recording", () => {
  it("starts and stops a recording and shows how long it has run", async () => {
    const start = vi.spyOn(api, "startRecording");
    const stop = vi.spyOn(api, "stopRecording");
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Replay" }));
    fireEvent.click(await screen.findByRole("button", { name: "Start recording" }));
    await screen.findByText("Recording started.");
    expect(start).toHaveBeenCalled();
    fireEvent.click(await screen.findByRole("button", { name: /^Stop recording \(0:0\d\)$/ }, { timeout: 4000 }));
    await screen.findByText("Recording saved.");
    expect(stop).toHaveBeenCalled();
  });

  it("cannot start while the recorder is not capturing", async () => {
    const { status } = await api.status();
    const snapshot = (phase: "Paused" | "WaitingForGame") => ({ status: { ...status!, phase }, replaySeconds: 60, hotkeys: [] });
    render(<Replay snapshot={snapshot("WaitingForGame")} clips={[]} run={run} show={() => {}} />);
    expect(screen.getByRole("button", { name: "Start recording" })).toHaveProperty("disabled", true);
    cleanup();
    // A recording that is running can always be stopped.
    render(<Replay snapshot={{ status: { ...status!, phase: "Paused", recording_seconds: 75 }, replaySeconds: 60, hotkeys: [] }}
      clips={[]} run={run} show={() => {}} />);
    expect(screen.getByRole("button", { name: "Stop recording (1:15)" })).toHaveProperty("disabled", false);
  });
});

describe("navigation", () => {
  it("has no Profiles page", async () => {
    render(<App />);
    await screen.findByRole("button", { name: "Settings" });
    expect(screen.queryByRole("button", { name: "Profiles" })).toBeNull();
  });
});

describe("leaving Settings with unsaved changes", () => {
  const edit = async (to = "45") => {
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Settings" }));
    const keep = (await screen.findByLabelText(/Keep the last/)) as HTMLInputElement;
    const old = keep.value;
    fireEvent.change(keep, { target: { value: to } });
    return { old };
  };
  const dialog = () => screen.queryByRole("alertdialog", { name: "Save your settings?" });
  const inDialog = (name: string) => fireEvent.click(within(screen.getByRole("alertdialog")).getByRole("button", { name }));
  const nav = (name: string) => fireEvent.click(screen.getByRole("button", { name }));

  it("Stay keeps Settings and the edit", async () => {
    await edit();
    nav("Library");
    expect(dialog()!.textContent).toContain("Save your changes to the settings before you go?");
    // The focus goes to Stay, which also scrolls the question into view.
    expect(document.activeElement).toBe(within(dialog()!).getByRole("button", { name: "Stay" }));
    inDialog("Stay");
    expect(dialog()).toBeNull();
    expect((screen.getByLabelText(/Keep the last/) as HTMLInputElement).value).toBe("45");
  });

  it("Discard leaves without saving", async () => {
    const save = vi.spyOn(api, "saveSettings");
    save.mockClear();
    const { old } = await edit();
    nav("Library");
    inDialog("Discard");
    expect(save).not.toHaveBeenCalled();
    nav("Settings");
    expect(((await screen.findByLabelText(/Keep the last/)) as HTMLInputElement).value).toBe(old);
  });

  it("Save saves and leaves", async () => {
    const save = vi.spyOn(api, "saveSettings");
    save.mockClear();
    await edit();
    nav("Library");
    inDialog("Save");
    await waitFor(() => expect(save).toHaveBeenCalled());
    expect(save.mock.calls[0][0].defaults.replay_seconds).toBe(45);
    await waitFor(() => expect(screen.getByRole("button", { name: "Library" }).getAttribute("aria-current")).toBe("page"));
  });

  it("Save in the question refuses a hotkey with no keys and stays", async () => {
    const save = vi.spyOn(api, "saveSettings");
    save.mockClear();
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Settings" }));
    fireEvent.click(await screen.findByRole("tab", { name: "Keys & overlay" }));
    fireEvent.click(screen.getByRole("button", { name: "Add hotkey" }));
    nav("Library");
    inDialog("Save");
    await waitFor(() => expect(screen.getByRole("status").textContent).toBe("A hotkey has no keys. Fix it on the Keys & overlay tab."));
    expect(save).not.toHaveBeenCalled();
    expect(screen.getByRole("tab", { name: "Keys & overlay" })).toBeTruthy();
  });

  it("describes both leave questions", async () => {
    await edit("47");
    nav("Library");
    const dlg = screen.getByRole("alertdialog");
    const id = dlg.getAttribute("aria-describedby")!;
    expect(document.getElementById(id)!.textContent).toContain("Save your changes to the settings");
  });

  it("a failed save keeps Settings open with the error", async () => {
    vi.spyOn(api, "saveSettings").mockRejectedValueOnce("disk full");
    await edit("50");
    nav("Library");
    inDialog("Save");
    await screen.findByText(/disk full/);
    expect((screen.getByLabelText(/Keep the last/) as HTMLInputElement).value).toBe("50");
    expect(dialog()).toBeNull();
    expect(screen.getByRole("button", { name: "Settings" }).getAttribute("aria-current")).toBe("page");
  });

  it("pressing the page you are on does nothing", async () => {
    await edit("55");
    nav("Settings");
    expect(dialog()).toBeNull();
  });

  it("asks when the recorder wants a clip shown", async () => {
    const clips = await api.clips();
    const now = await api.status();
    const asking = (id: number) => ({ ...now, status: { ...now.status!, show_clip: { id, path: clips[2].path } } });
    const status = vi.spyOn(api, "status").mockResolvedValue(asking(1));
    await edit("60");
    status.mockResolvedValue(asking(2));
    fireEvent(document, new Event("visibilitychange"));
    await waitFor(() => expect(dialog()).toBeTruthy());
    status.mockRestore();
  });

  it("does not ask without changes or when switching tabs", async () => {
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Settings" }));
    await screen.findByLabelText(/Keep the last/);
    fireEvent.click(screen.getByRole("tab", { name: "Sound" }));
    nav("Library");
    expect(dialog()).toBeNull();
    expect(screen.getByRole("button", { name: "Library" }).getAttribute("aria-current")).toBe("page");
  });
});

describe("V2 import", () => {
  it("cannot import until the summary has been confirmed, and can be undone", async () => {
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Settings" }));
    fireEvent.click(await screen.findByRole("tab", { name: "Advanced" }));
    fireEvent.click(await screen.findByRole("button", { name: "Review import" }));
    const apply = screen.getByRole("button", { name: "Import V2 settings" });
    expect(apply).toHaveProperty("disabled", true);
    fireEvent.click(screen.getByLabelText("Replace my V3 settings and profiles with these"));
    expect(apply).toHaveProperty("disabled", false);
    fireEvent.click(apply);
    fireEvent.click(await screen.findByRole("button", { name: "Undo the import" }));
    await screen.findByText("Your earlier settings are back.");
  });
});

describe("rules", () => {
  it("allows saving only when something is buffered", () => {
    expect(canSave("Buffering") && canSave("Paused") && canSave("PrivacyMasking")).toBe(true);
    expect(canSave("WaitingForGame") || canSave("Faulted") || canSave("StoragePaused")).toBe(false);
    expect(canSave("WaitingForGame", 40)).toBe(true);
    expect(canSave("StoragePaused", 40)).toBe(false);
  });

  it("formats times and sizes", () => {
    expect(clock(75)).toBe("1:15");
    expect(size(3 * 1024 ** 3)).toBe("3.0 GB");
  });

  it("keeps trashed clips out of every shelf but the trash", async () => {
    const clips = (await api.clips()).map((c, i) => ({ ...c, trashed: i === 0 }));
    expect(filterClips(clips, "All", "", "")).toHaveLength(clips.length - 1);
    expect(filterClips(clips, "Trash", "", "")).toEqual([clips[0]]);
    expect(filterClips(clips, "All", "Rocket League", "rocket")).toHaveLength(1);
  });
});

describe("opening a clip", () => {
  it("opens a recent clip in the Library", async () => {
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Replay" }));
    fireEvent.click(await screen.findByRole("button", { name: /Rocket League clip 3/ }));
    await screen.findByRole("region", { name: "Rocket League clip 3" });
  });

  it("shows the clip Studio was started for", async () => {
    const clips = await api.clips();
    vi.spyOn(api, "startClip").mockResolvedValueOnce(clips[2].path);
    render(<App />);
    await screen.findByRole("region", { name: clips[2].name });
  });

  it("shows a clip the recorder asks for, but not one asked for before the window opened", async () => {
    const clips = await api.clips();
    const now = await api.status();
    const asking = (id: number, path: string) => ({ ...now, status: { ...now.status!, show_clip: { id, path } } });
    const status = vi.spyOn(api, "status").mockResolvedValue(asking(4, clips[3].path));
    render(<App />);
    await waitFor(() => expect(status).toHaveBeenCalled());
    await new Promise((done) => setTimeout(done, 0));
    expect(screen.queryByRole("region", { name: clips[3].name })).toBeNull();
    // A click on the message: a new id. Showing the window polls at once.
    status.mockResolvedValue(asking(5, clips[2].path));
    fireEvent(document, new Event("visibilitychange"));
    await screen.findByRole("region", { name: clips[2].name });
  });
});

describe("first-start card", () => {
  it("shows once on Replay, opens Settings on Basics, and is gone after Done", async () => {
    const config = await api.settings();
    let stored = { ...config, welcome_pending: true };
    vi.spyOn(api, "settings").mockImplementation(async () => stored);
    vi.spyOn(api, "saveSettings").mockImplementation(async (c) => { stored = c; });
    vi.spyOn(api, "clips").mockResolvedValue([]);
    const first = render(<App />);
    await screen.findByRole("region", { name: "Welcome" });
    fireEvent.click(screen.getByRole("button", { name: "Change the clip folder" }));
    expect((await screen.findByRole("tab", { name: "Basics" })).getAttribute("aria-selected")).toBe("true");
    first.unmount();
    render(<App />);
    expect(await screen.findByRole("button", { name: "Save replay" })).toBeTruthy();
    expect(screen.queryByRole("region", { name: "Welcome" })).toBeNull();
  });

  it("closes with Done", async () => {
    const config = await api.settings();
    vi.spyOn(api, "settings").mockResolvedValue({ ...config, welcome_pending: true });
    vi.spyOn(api, "saveSettings").mockResolvedValue();
    vi.spyOn(api, "clips").mockResolvedValue([]);
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Done" }));
    expect(screen.queryByRole("region", { name: "Welcome" })).toBeNull();
  });
});

describe("add-ons", () => {
  const withNote = async (voice: boolean, installed = false) => {
    const config = await api.settings();
    let stored = { ...config, addons_note_pending: true, voice_clip: { ...config.voice_clip, enabled: voice } };
    vi.spyOn(api, "settings").mockImplementation(async () => structuredClone(stored));
    const save = vi.spyOn(api, "saveSettings").mockImplementation(async (c) => { stored = c; });
    vi.spyOn(api, "addons").mockResolvedValue({ voice: { installed, version: installed ? "0.5.0" : null, current: installed } });
    vi.spyOn(api, "clips").mockResolvedValue([]);
    return save;
  };

  it("puts Add-ons between Library and Settings", async () => {
    render(<App />);
    const nav = await screen.findByRole("navigation", { name: "Sections" });
    expect(within(nav).getAllByRole("button").map((b) => b.textContent)).toEqual(["Replay", "Library", "Add-ons", "Settings"]);
  });

  it("shows the note to someone who used Voice clipping, and Open Add-ons opens the page and clears it", async () => {
    const save = await withNote(true);
    render(<App />);
    await screen.findByRole("region", { name: "Voice clipping moved" });
    fireEvent.click(screen.getByRole("button", { name: "Open Add-ons" }));
    await screen.findByRole("heading", { name: "Add-ons" });
    expect(screen.queryByRole("region", { name: "Voice clipping moved" })).toBeNull();
    await waitFor(() => expect(save.mock.calls.at(-1)![0].addons_note_pending).toBe(false));
  });

  it("Not now clears the note", async () => {
    const save = await withNote(true);
    render(<App />);
    fireEvent.click(await screen.findByRole("button", { name: "Not now" }));
    expect(screen.queryByRole("region", { name: "Voice clipping moved" })).toBeNull();
    await waitFor(() => expect(save.mock.calls.at(-1)![0].addons_note_pending).toBe(false));
  });

  it("shows no note with Voice clipping off, and clears the flag", async () => {
    const save = await withNote(false);
    render(<App />);
    await waitFor(() => expect(save).toHaveBeenCalled());
    expect(save.mock.calls[0][0].addons_note_pending).toBe(false);
    expect(screen.queryByRole("region", { name: "Voice clipping moved" })).toBeNull();
  });
});
