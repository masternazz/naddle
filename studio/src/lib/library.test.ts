import { describe, expect, it } from "vitest";
import type { Clip } from "./contracts";
import { saveKey, between, olderThan, cardName, nestEdits, sessions, sessionTitle } from "./library";

const base: Clip = {
  path: "C:\\c\\Valorant\\x.mp4", name: "", game: "Valorant", bytes: 1, modifiedMs: 0,
  favorite: false, trashed: false, lengthMs: null, editedFrom: null,
};

describe("card names", () => {
  it("leaves out the game the folder already names, and says what an unnamed clip is", () => {
    const named = (name: string) => cardName({ ...base, name });
    expect(named("Valorant 2026-12-08 21-14-02")).toBe("Replay");
    expect(named("Valorant session 2026-12-08 21-14-02")).toBe("Recording");
    expect(named("Valorant 2026-12-08 21-14-02 (2) edited")).toBe("Replay (2) edited");
    expect(named("Valorant ace on B")).toBe("ace on B");
    expect(named("insane clutch")).toBe("insane clutch");
    expect(named("Valorant")).toBe("Valorant");
  });
});

const at = (game: string, h: number, m: number, extra: Partial<Clip> = {}): Clip => ({
  ...base, path: `C:\\c\\${game}\\${h}-${m}.mp4`, name: `${game} ${h}-${m}`, game,
  modifiedMs: new Date(2026, 11, 8, h, m).getTime(), ...extra,
});

describe("edits", () => {
  it("lists an edit under its original in the same folder", () => {
    const original = at("Valorant", 21, 0);
    const edit = at("Valorant", 22, 0, { name: "best bit", path: "C:\\c\\Valorant\\best bit.mp4", editedFrom: "21-0.mp4" });
    const elsewhere = at("Deadlock", 22, 5, { editedFrom: "21-0.mp4" });
    expect(nestEdits([elsewhere, edit, original]).map((i) => [i.clip.name, i.edits.map((e) => e.name)])).toEqual([
      ["Deadlock 22-5", []],
      ["Valorant 21-0", ["best bit"]],
    ]);
  });

  const shape = (clips: Clip[]) => nestEdits(clips).map((i) => [i.clip.name, i.edits.map((e) => e.name)]);
  const named = (name: string, editedFrom: string | null) =>
    at("Valorant", 1, 0, { name, path: `C:\\c\\Valorant\\${name}.mp4`, editedFrom });

  it("keeps a clip that names itself, a cycle and a chain visible", () => {
    expect(shape([named("a", "a.mp4")])).toEqual([["a", []]]);
    expect(shape([named("a", "b.mp4"), named("b", "a.mp4")])).toEqual([["a", []], ["b", []]]);
    expect(shape([named("a", null), named("b", "a.mp4"), named("c", "b.mp4")])).toEqual([
      ["a", ["b"]],
      ["c", []],
    ]);
  });

  it("keeps an edit whose original is missing at the top level", () => {
    expect(shape([named("b", "gone.mp4")])).toEqual([["b", []]]);
  });

  it("finds the original whatever the case of its path", () => {
    expect(shape([named("a", null), named("b", "A.MP4")])).toEqual([["a", ["b"]]]);
  });

  it("lists every clip exactly once", () => {
    const list = [
      named("a", null), named("b", "a.mp4"), named("c", "b.mp4"), named("d", "d.mp4"),
      named("e", "f.mp4"), named("f", "e.mp4"), named("g", "none.mp4"), at("Deadlock", 2, 0),
    ];
    const out = nestEdits(list).flatMap(({ clip, edits }) => [clip, ...edits]);
    expect(out.map((c) => c.path).sort()).toEqual(list.map((c) => c.path).sort());
  });
});

describe("sessions", () => {
  it("groups clips of one game less than 30 minutes apart, newest first", () => {
    const now = new Date(2026, 11, 8, 23, 59).getTime();
    const list = [at("Valorant", 23, 40), at("Deadlock", 23, 30), at("Valorant", 23, 15), at("Valorant", 21, 2), at("Valorant", 20, 40)];
    const found = sessions(nestEdits(list));
    expect(found.map((s) => [s.game, s.items.length])).toEqual([["Valorant", 2], ["Deadlock", 1], ["Valorant", 2]]);
    expect(sessionTitle(found[0], now)).toBe("Tuesday 8 Dec · Valorant · 23:15-23:40 · 2 clips");
    expect(sessionTitle(found[1], now)).toBe("Tuesday 8 Dec · Deadlock · 23:30 · 1 clip");
  });

  it("counts edits in their original's session", () => {
    const original = at("Valorant", 21, 0);
    const edit = at("Valorant", 23, 0, { name: "best bit", path: "C:\\c\\Valorant\\best bit.mp4", editedFrom: "21-0.mp4" });
    const [only] = sessions(nestEdits([edit, original]));
    expect(sessionTitle(only, new Date(2026, 11, 8, 23, 59).getTime())).toBe("Tuesday 8 Dec · Valorant · 21:00 · 2 clips");
  });
});

describe("picking", () => {
  it("takes a range in screen order from either end", () => {
    const order = ["a", "b", "c", "d"];
    expect(between(order, "b", "d")).toEqual(["b", "c", "d"]);
    expect(between(order, "d", "b")).toEqual(["b", "c", "d"]);
    expect(between(order, "gone", "c")).toEqual(["c"]);
  });

  it("picks clips older than a number of days, never favorites", () => {
    const now = new Date(2026, 11, 8, 12, 0).getTime();
    const old = { ...base, path: "old", modifiedMs: now - 40 * 86_400_000 };
    const loved = { ...old, path: "loved", favorite: true };
    const recent = { ...base, path: "recent", modifiedMs: now - 2 * 86_400_000 };
    expect(olderThan([old, loved, recent], 30, now)).toEqual(["old"]);
  });
});

it("names the first key that saves a replay", () => {
  expect(saveKey([{ keys: "Ctrl+Shift+F11", action: "ToggleRecording" }, { keys: "Alt+F5", action: { SaveReplay: { seconds: 30 } } }])).toBe("Alt+F5");
  expect(saveKey([{ keys: "Ctrl+Shift+F11", action: "ToggleRecording" }])).toBeNull();
});
