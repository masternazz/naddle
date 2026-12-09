import { expect, it } from "vitest";
import { when } from "./format";

it("says when a clip was saved in words", () => {
  const now = new Date(2026, 11, 8, 22, 0).getTime(); // Tuesday 8 Dec 2026
  const at = (day: number, h: number, m: number, year = 2026) => new Date(year, 11, day, h, m).getTime();
  expect(when(at(8, 21, 14), now)).toBe("Today 21:14");
  expect(when(at(7, 9, 5), now)).toBe("Yesterday 09:05");
  expect(when(at(3, 21, 14), now)).toBe("Thu 21:14");
  expect(when(at(1, 21, 14), now)).toBe("1 Dec 21:14");
  expect(when(at(30, 8, 0, 2025), now)).toBe("30 Dec 2025 08:00");
});
