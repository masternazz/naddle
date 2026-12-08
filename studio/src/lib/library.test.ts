import { describe, expect, it } from "vitest";
import type { Clip } from "./contracts";
import { cardName } from "./library";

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
