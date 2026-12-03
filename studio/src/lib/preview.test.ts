import { expect, it } from "vitest";
import { follow } from "./preview";

it("leaves a track alone that is close enough", () => {
  expect(follow(0.03, 1)).toBe(1);
  expect(follow(-0.03, 1)).toBe(1);
});

it("brings a track that is off into line without a jump, and then plays at normal speed again", () => {
  for (const start of [0.3, -0.3, 0.05]) {
    let behind = start;
    let rate = 1;
    for (let frame = 0; frame < 60 * 15; frame++) {
      const next = follow(behind, rate);
      expect(next).not.toBe("jump");
      rate = next as number;
      behind -= (rate - 1) / 60;
    }
    expect(Math.abs(behind)).toBeLessThan(0.011);
    expect(rate).toBe(1);
  }
});

it("jumps when far off, or right after Play", () => {
  expect(follow(0.1, 1, true)).toBe("jump");
  expect(follow(0.03, 1, true)).toBe(1);
  expect(follow(0.5, 1)).toBe("jump");
  expect(follow(-2, 1)).toBe("jump");
});
