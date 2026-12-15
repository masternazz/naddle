import { describe, expect, it } from "vitest";
import {
  alignStart, buildRequest, commit, copyNote, copyRanges, cropBox, earlyStarts, endAt, gaps, keptSeconds, mergeTouching, nextKept,
  parseMegabytes, partIndexAt, preciseClock, reducePeaks, redo, removePart, replace, setEdge, settle, split, startAt, startHistory,
  tickStep, undo, unchangedTracks, visibleTicks,
} from "./timeline";

const whole = [{ start: 0, end: 60 }];

describe("split and remove", () => {
  it("splits the part under the time into two that meet", () => {
    expect(split(whole, 20)).toEqual([{ start: 0, end: 20 }, { start: 20, end: 60 }]);
  });
  it("refuses a split in a removed stretch, at an end, or leaving less than 0.1 s", () => {
    const parts = [{ start: 0, end: 10 }, { start: 20, end: 30 }];
    expect(split(parts, 15)).toBe(parts);
    expect(split(parts, 20)).toBe(parts);
    expect(split(parts, 10)).toBe(parts);
    expect(split(parts, 20.05)).toBe(parts);
    expect(split(parts, 29.95)).toBe(parts);
    expect(split(parts, 20.1)).not.toBe(parts);
  });
  it("removes a middle part and shows it as a gap", () => {
    const three = split(split(whole, 10), 20);
    const cut = removePart(three, 1);
    expect(cut).toEqual([{ start: 0, end: 10 }, { start: 20, end: 60 }]);
    expect(gaps(cut, 60)).toEqual([{ start: 10, end: 20 }]);
    expect(keptSeconds(cut)).toBe(50);
  });
  it("never removes the last part", () => {
    expect(removePart(whole, 0)).toBe(whole);
    expect(removePart(split(whole, 5), 7)).toEqual([{ start: 0, end: 5 }, { start: 5, end: 60 }]);
  });
  it("gaps include both ends", () => {
    expect(gaps([{ start: 5, end: 10 }], 20)).toEqual([{ start: 0, end: 5 }, { start: 10, end: 20 }]);
  });
  it("finds the part at a time", () => {
    const parts = [{ start: 0, end: 10 }, { start: 20, end: 30 }];
    expect([partIndexAt(parts, 0), partIndexAt(parts, 9.99), partIndexAt(parts, 10), partIndexAt(parts, 25)]).toEqual([0, 0, -1, 1]);
  });
});

describe("dragging ends", () => {
  const parts = [{ start: 5, end: 10 }, { start: 20, end: 30 }];
  it("stays clear of neighbours, the clip ends and 0.1 s", () => {
    expect(setEdge(parts, 1, "start", 2, 40)[1].start).toBe(10);
    expect(setEdge(parts, 0, "start", -3, 40)[0].start).toBe(0);
    expect(setEdge(parts, 0, "end", 99, 40)[0].end).toBe(20);
    expect(setEdge(parts, 1, "end", 99, 40)[1].end).toBe(40);
    expect(setEdge(parts, 0, "end", 1, 40)[0].end).toBe(5.1);
    expect(setEdge(parts, 1, "start", 99, 40)[1].start).toBe(29.9);
  });
  it("returns the same object when nothing moves, and ignores a bad index", () => {
    expect(setEdge(parts, 0, "end", 10, 40)).toBe(parts);
    expect(setEdge(parts, 5, "end", 10, 40)).toBe(parts);
  });
  it("keeps tenths exact", () => {
    expect(setEdge(parts, 0, "end", 10 + 0.1 + 0.2, 40)[0].end).toBe(10.3);
  });
});

describe("playback skipping", () => {
  const parts = [{ start: 5, end: 10 }, { start: 20, end: 30 }];
  it("jumps over removed parts and ends after the last", () => {
    expect(nextKept(parts, 7)).toBe(7);
    expect(nextKept(parts, 0)).toBe(5);
    expect(nextKept(parts, 10)).toBe(20);
    expect(nextKept(parts, 30)).toBeNull();
  });
});

describe("full quality copy", () => {
  const keys = [0, 2, 4, 6, 8, 10];
  it("aligns to the keyframe at or before", () => {
    expect(alignStart(keys, 5)).toBe(4);
    expect(alignStart(keys, 4)).toBe(4);
    expect(alignStart(keys, 0.5)).toBe(0);
    expect(alignStart([], 5)).toBe(5);
    expect(alignStart([6], 5)).toBe(5);
  });
  it("marks where a part really starts early, and not where it is exact", () => {
    expect(earlyStarts([{ start: 5, end: 7 }, { start: 8, end: 9 }], keys)).toEqual([4]);
  });
  it("joins parts that meet once aligned", () => {
    const parts = [{ start: 1, end: 5 }, { start: 5.5, end: 9 }];
    expect(copyRanges(parts, keys)).toEqual([{ start: 0, end: 9, chosen: 1 }]);
    expect(earlyStarts(parts, keys)).toEqual([0]);
  });
  it("keeps parts apart when a keyframe gap separates them", () => {
    const parts = [{ start: 0, end: 3 }, { start: 7, end: 9 }];
    expect(copyRanges(parts, keys)).toEqual([{ start: 0, end: 3, chosen: 0 }, { start: 6, end: 9, chosen: 7 }]);
  });
  it("joins parts that overlap after alignment", () => {
    expect(copyRanges([{ start: 0, end: 5 }, { start: 5, end: 9 }], keys)).toHaveLength(1);
  });
});

describe("request", () => {
  it("merges parts that touch and carries tracks and output", () => {
    const tracks = [{ volume_percent: 100, in_mix: true, muted: false, clean_voice: false, mono: false, balance: 0 }];
    const request = buildRequest([{ start: 0, end: 5 }, { start: 5, end: 8 }, { start: 12, end: 14 }], tracks, "Copy");
    expect(request).toEqual({ keep: [{ start: 0, end: 8 }, { start: 12, end: 14 }], tracks, output: "Copy" });
    expect(mergeTouching([])).toEqual([]);
  });
});

describe("undo", () => {
  it("undoes and redoes, and a new change drops the redo list", () => {
    let h = startHistory(whole);
    const a = split(whole, 10);
    h = commit(h, a);
    h = commit(h, removePart(a, 0));
    h = undo(h);
    expect(h.present).toBe(a);
    h = undo(h);
    expect(h.present).toBe(whole);
    expect(undo(h)).toBe(h);
    h = redo(h);
    expect(h.present).toBe(a);
    h = commit(h, split(a, 30));
    expect(redo(h)).toBe(h);
  });
  it("ignores a commit of the same thing", () => {
    const h = startHistory(whole);
    expect(commit(h, whole)).toBe(h);
  });
  it("makes a whole drag one undo step, or none", () => {
    let h = startHistory(whole);
    h = replace(h, [{ start: 1, end: 60 }]);
    h = replace(h, [{ start: 2, end: 60 }]);
    h = settle(h, whole);
    expect(h.past).toEqual([whole]);
    expect(undo(h).present).toBe(whole);
    const still = startHistory(whole);
    expect(settle(still, whole)).toBe(still);
  });
});

describe("drawing", () => {
  it("keeps ruler labels about 80 px apart and only for the view", () => {
    expect(tickStep(100)).toBe(1);
    expect(tickStep(0.5)).toBe(300);
    expect(visibleTicks(10, 14, 100)).toEqual([10, 11, 12, 13, 14]);
    expect(visibleTicks(0, 3600, 0.5).length).toBeLessThan(30);
  });
  it("reduces peaks to the loudest per pixel", () => {
    const peaks = [1, 9, 2, 3, 4, 8, 5, 6, 0, 0];
    // 10 peaks a second over 1 s, 5 px wide: two peaks a pixel.
    expect(Array.from(reducePeaks(peaks, 10, 0, 5, 5))).toEqual([9, 3, 8, 6, 0]);
  });
  it("gives each pixel at least one peak when zoomed in, and zero past the end", () => {
    expect(Array.from(reducePeaks([10, 20], 2, 0, 20, 3))).toEqual([10, 10, 10]);
    expect(Array.from(reducePeaks([10, 20], 2, 0.5, 4, 8))).toEqual([20, 20, 0, 0, 0, 0, 0, 0]);
  });
  it("handles an hour of peaks quickly", () => {
    const hour = new Uint8Array(72_000).fill(5);
    hour[40_001] = 99;
    const started = performance.now();
    const columns = reducePeaks(hour, 20, 0, 1000 / 3600, 1000);
    expect(Math.max(...columns)).toBe(99);
    expect(performance.now() - started).toBeLessThan(200);
  });
  it("places the crop box on the video", () => {
    expect(cropBox("Original", 16 / 9)).toBeNull();
    const v = cropBox({ Vertical: { center_percent: 50 } }, 16 / 9)!;
    expect(v.width).toBeCloseTo(31.64, 1);
    expect(v.left).toBeCloseTo(34.18, 1);
    expect(cropBox({ Vertical: { center_percent: 0 } }, 16 / 9)!.left).toBe(0);
    const edge = cropBox({ Square: { center_percent: 100 } }, 16 / 9)!;
    expect(edge.left + edge.width).toBeCloseTo(100);
    expect(cropBox({ Square: { center_percent: 50 } }, 0.5)).toEqual({ left: 0, width: 100 });
  });
  it("parses the size limit and the clock", () => {
    expect([parseMegabytes("20"), parseMegabytes(" 8 "), parseMegabytes("0"), parseMegabytes(""), parseMegabytes("1.5"), parseMegabytes("-3")])
      .toEqual([20, 8, null, null, null, null]);
    expect(preciseClock(83.44)).toBe("1:23.4");
    expect(preciseClock(-2)).toBe("0:00.0");
  });
});

describe("start here and end here", () => {
  it("trims one part to the playhead", () => {
    expect(startAt(whole, 5)).toEqual([{ start: 5, end: 60 }]);
    expect(endAt(whole, 20)).toEqual([{ start: 0, end: 20 }]);
    expect(endAt(startAt(whole, 5), 20)).toEqual([{ start: 5, end: 20 }]);
  });
  it("drops the parts on the far side, and leaves a removed stretch removed", () => {
    const parts = [{ start: 0, end: 10 }, { start: 20, end: 30 }, { start: 40, end: 60 }];
    expect(startAt(parts, 25)).toEqual([{ start: 25, end: 30 }, { start: 40, end: 60 }]);
    expect(startAt(parts, 15)).toEqual([{ start: 20, end: 30 }, { start: 40, end: 60 }]);
    expect(endAt(parts, 25)).toEqual([{ start: 0, end: 10 }, { start: 20, end: 25 }]);
    expect(endAt(parts, 35)).toEqual([{ start: 0, end: 10 }, { start: 20, end: 30 }]);
  });
  it("keeps at least 0.1 s and changes nothing at the clip's own ends", () => {
    expect(startAt(whole, 59.99)).toEqual([{ start: 59.9, end: 60 }]);
    expect(endAt(whole, 0.05)).toEqual([{ start: 0, end: 0.1 }]);
    expect(startAt(whole, 0)).toBe(whole);
    expect(startAt(whole, 60)).toBe(whole);
    expect(endAt(whole, 60)).toBe(whole);
    expect(endAt(whole, 0)).toBe(whole);
  });
});

describe("the note on a full quality copy", () => {
  const keyframes = [0, 2, 4, 6];
  it("says how far before the cut it starts", () => {
    expect(copyNote([{ start: 5.4, end: 6 }], keyframes)).toBe("The picture is not re-encoded, so it starts 1.4 s before your cut.");
    expect(copyNote([{ start: 1, end: 1.5 }, { start: 5.4, end: 6 }], keyframes))
      .toBe("The picture is not re-encoded, so a part starts up to 1.4 s before your cut.");
  });
  it("says so when every part starts on a keyframe", () => {
    expect(copyNote([{ start: 4, end: 6 }], keyframes)).toBe("The picture is not re-encoded. It starts right at your cut.");
    expect(copyNote([{ start: 0, end: 1 }, { start: 4, end: 6 }], keyframes)).toBe("The picture is not re-encoded. Each part starts right at your cut.");
  });
  it("never says 0.0 s for a cut a hair after a keyframe", () => {
    expect(copyNote([{ start: 4.01, end: 6 }], keyframes)).toBe("The picture is not re-encoded, so it starts 0.1 s before your cut.");
  });
});

describe("a quick trim", () => {
  it("keeps every track as the clip has it", () => {
    const details = {
      seconds: 30, keyframes: [0], has_mix: true,
      tracks: [{ name: "Game", in_mix: true, volume_percent: 100 }, { name: "Microphone", in_mix: false, volume_percent: 80 }],
    };
    expect(buildRequest([{ start: 2, end: 20 }], unchangedTracks(details), "Copy")).toEqual({
      keep: [{ start: 2, end: 20 }],
      tracks: [
        { volume_percent: 100, in_mix: true, muted: false, clean_voice: false, mono: false, balance: 0 },
        { volume_percent: 80, in_mix: false, muted: false, clean_voice: false, mono: false, balance: 0 },
      ],
      output: "Copy",
    });
  });
});
