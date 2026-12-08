import { describe, expect, it } from "vitest";
import type { Clip } from "./contracts";
import { cardName, nestEdits } from "./library";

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
});
