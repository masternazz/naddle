// Pure editing logic for the clip editor: no DOM, no clock. Times are seconds.
import type { ClipDetails, EditOutput, EditRequest, KeepRange, Shape, TrackEdit } from "./contracts";

export const MIN_PART = 0.1;
const EPS = 1e-6;

/** A kept part of the clip. Everything outside the parts is removed. */
export type Part = KeepRange;

export const round = (n: number) => Math.round(n * 1000) / 1000;

/** The part the time falls in (start included, end not), or -1 inside a removed stretch. */
export function partIndexAt(parts: Part[], t: number): number {
  return parts.findIndex((p) => t >= p.start - EPS && t < p.end - EPS);
}

/** Cuts the part at `t`. Both halves must stay at least MIN_PART long, else nothing changes. */
export function split(parts: Part[], t: number): Part[] {
  const at = partIndexAt(parts, t);
  if (at < 0) return parts;
  const p = parts[at];
  if (t - p.start < MIN_PART - EPS || p.end - t < MIN_PART - EPS) return parts;
  const cut = round(t);
  return [...parts.slice(0, at), { start: p.start, end: cut }, { start: cut, end: p.end }, ...parts.slice(at + 1)];
}

/** Removes a part. The last one cannot go: a clip needs something to keep. */
export function removePart(parts: Part[], index: number): Part[] {
  if (parts.length <= 1 || index < 0 || index >= parts.length) return parts;
  return parts.filter((_, i) => i !== index);
}

/** Moves one end of a part. It stays inside the clip, clear of its neighbours, and MIN_PART long. */
export function setEdge(parts: Part[], index: number, edge: "start" | "end", value: number, duration: number): Part[] {
  const p = parts[index];
  if (!p) return parts;
  const before = index > 0 ? parts[index - 1].end : 0;
  const after = index < parts.length - 1 ? parts[index + 1].start : duration;
  const next =
    edge === "start"
      ? { start: round(Math.min(Math.max(value, before), p.end - MIN_PART)), end: p.end }
      : { start: p.start, end: round(Math.max(Math.min(value, after), p.start + MIN_PART)) };
  if (next.start === p.start && next.end === p.end) return parts;
  return parts.map((q, i) => (i === index ? next : q));
}

/** Where playback should be: `t` if it is kept, else the start of the next kept part, else null (the end). */
export function nextKept(parts: Part[], t: number): number | null {
  if (partIndexAt(parts, t) >= 0) return t;
  return parts.find((p) => p.start > t)?.start ?? null;
}

export const keptSeconds = (parts: Part[]) => parts.reduce((sum, p) => sum + (p.end - p.start), 0);

/** The removed stretches, for drawing. */
export function gaps(parts: Part[], duration: number): Part[] {
  const out: Part[] = [];
  let at = 0;
  for (const p of parts) {
    if (p.start > at + EPS) out.push({ start: at, end: p.start });
    at = p.end;
  }
  if (duration > at + EPS) out.push({ start: at, end: duration });
  return out;
}

/** Parts that touch become one, so nothing plays twice and the request has no zero-length seams. */
export function mergeTouching(parts: Part[]): Part[] {
  const out: Part[] = [];
  for (const p of parts) {
    const last = out[out.length - 1];
    if (last && p.start <= last.end + EPS) out[out.length - 1] = { start: last.start, end: Math.max(last.end, p.end) };
    else out.push({ ...p });
  }
  return out;
}

/** The keyframe at or before `t`; `t` itself when the list says nothing about it. */
export function alignStart(keyframes: number[], t: number): number {
  let best = -1;
  for (const k of keyframes) if (k <= t + EPS && k > best) best = k;
  return best < 0 ? t : best;
}

/** What a full quality copy really holds: each part starts at its keyframe, and parts that meet are joined. */
export interface CopyRange extends Part {
  /** Where the first part in this range was asked to start. */
  chosen: number;
}
export function copyRanges(parts: Part[], keyframes: number[]): CopyRange[] {
  const out: CopyRange[] = [];
  for (const p of parts) {
    const start = alignStart(keyframes, p.start);
    const last = out[out.length - 1];
    if (last && start <= last.end + EPS) last.end = Math.max(last.end, p.end);
    else out.push({ start, end: p.end, chosen: p.start });
  }
  return out;
}

/** Times to draw a thin line at: where a copy starts earlier than asked. */
export const earlyStarts = (parts: Part[], keyframes: number[]) =>
  copyRanges(parts, keyframes).filter((r) => r.chosen - r.start > EPS).map((r) => r.start);

/** "Start here": everything before `t` goes. Parts wholly before it are removed and the part that reaches past it
 * starts at `t`, keeping at least MIN_PART. In a removed stretch the next part keeps its own start. */
export function startAt(parts: Part[], t: number): Part[] {
  const at = parts.findIndex((p) => p.end > t + EPS);
  if (at < 0) return parts;
  const p = parts[at];
  const start = round(Math.max(p.start, Math.min(t, p.end - MIN_PART)));
  if (at === 0 && start === p.start) return parts;
  return [{ start, end: p.end }, ...parts.slice(at + 1)];
}

/** "End here": everything after `t` goes, the same way from the other side. */
export function endAt(parts: Part[], t: number): Part[] {
  let at = -1;
  for (let i = 0; i < parts.length; i++) if (parts[i].start < t - EPS) at = i;
  if (at < 0) return parts;
  const p = parts[at];
  const end = round(Math.min(p.end, Math.max(t, p.start + MIN_PART)));
  if (at === parts.length - 1 && end === p.end) return parts;
  return [...parts.slice(0, at), { start: p.start, end }];
}

/** What Save as says about a full quality copy: it starts at the keyframe before each cut, so by how much. */
export function copyNote(parts: Part[], keyframes: number[]): string {
  const ranges = copyRanges(parts, keyframes);
  const most = Math.max(0, ...ranges.map((r) => r.chosen - r.start));
  if (most <= EPS) {
    return ranges.length > 1
      ? "The picture is not re-encoded. Each part starts right at your cut."
      : "The picture is not re-encoded. It starts right at your cut.";
  }
  const early = Math.max(0.1, Math.round(most * 10) / 10).toFixed(1);
  return ranges.length > 1
    ? `The picture is not re-encoded, so a part starts up to ${early} s before your cut.`
    : `The picture is not re-encoded, so it starts ${early} s before your cut.`;
}

export function buildRequest(parts: Part[], tracks: TrackEdit[], output: EditOutput): EditRequest {
  return { keep: mergeTouching(parts).map(({ start, end }) => ({ start, end })), tracks, output };
}

/** The clip's tracks as they are: what the editor starts from and what a quick trim keeps. */
export const unchangedTracks = (details: ClipDetails): TrackEdit[] =>
  details.tracks.map((x) => ({ volume_percent: x.volume_percent, in_mix: x.in_mix, muted: false, clean_voice: false, mono: false, balance: 0 }));

// --- Undo ---

export interface History<T> {
  past: T[];
  present: T;
  future: T[];
}
const LIMIT = 200;
export const startHistory = <T>(present: T): History<T> => ({ past: [], present, future: [] });
export function commit<T>(h: History<T>, next: T): History<T> {
  return next === h.present ? h : { past: [...h.past, h.present].slice(-LIMIT), present: next, future: [] };
}
/** A change that is still going (a drag): it does not become an undo step yet. */
export const replace = <T>(h: History<T>, next: T): History<T> => ({ ...h, present: next });
/** Ends a drag that began at `base`: one undo step, or none when nothing moved. */
export const settle = <T>(h: History<T>, base: T): History<T> =>
  h.present === base ? h : { past: [...h.past, base].slice(-LIMIT), present: h.present, future: [] };
export const undo = <T>(h: History<T>): History<T> =>
  h.past.length === 0 ? h : { past: h.past.slice(0, -1), present: h.past[h.past.length - 1], future: [h.present, ...h.future] };
export const redo = <T>(h: History<T>): History<T> =>
  h.future.length === 0 ? h : { past: [...h.past, h.present], present: h.future[0], future: h.future.slice(1) };

// --- Drawing ---

const STEPS = [0.1, 0.5, 1, 2, 5, 10, 30, 60, 300, 600, 1800, 3600];
/** Seconds between ruler labels, so they stay about 80 px apart. */
export const tickStep = (pxPerSecond: number) => STEPS.find((s) => s * pxPerSecond >= 80) ?? STEPS[STEPS.length - 1];

/** Ruler labels in view only: a long clip zoomed in never gets thousands of them. */
export function visibleTicks(from: number, to: number, pxPerSecond: number): number[] {
  const step = tickStep(pxPerSecond);
  const out: number[] = [];
  for (let t = Math.max(0, Math.ceil(from / step - EPS) * step); t <= to + EPS; t += step) out.push(round(t));
  return out;
}

/** One value per pixel column (the loudest peak in it) for the stretch that starts at `from` seconds. */
export function reducePeaks(peaks: ArrayLike<number>, perSecond: number, from: number, pxPerSecond: number, width: number): Uint8Array {
  const out = new Uint8Array(Math.max(0, Math.floor(width)));
  for (let x = 0; x < out.length; x++) {
    const first = Math.max(0, Math.floor(((from + x / pxPerSecond) * perSecond) + EPS));
    const last = Math.min(peaks.length - 1, Math.max(first, Math.ceil((from + (x + 1) / pxPerSecond) * perSecond - EPS) - 1));
    let top = 0;
    for (let i = first; i <= last; i++) if (peaks[i] > top) top = peaks[i];
    out[x] = first < peaks.length ? Math.min(100, top) : 0;
  }
  return out;
}

export const ZOOMS = [1, 2, 4, 8, 16, 32];
/** The heights a smaller file for sharing can have; naddle-core's `EditChoices` takes the same. */
export const SHARE_HEIGHTS = [1080, 720, 480];

/** The part of the video a vertical or square export keeps, in percent of the video's width. */
export function cropBox(shape: Shape, videoAspect: number): { left: number; width: number } | null {
  if (shape === "Original") return null;
  const [ratio, center] = "Vertical" in shape ? [9 / 16, shape.Vertical.center_percent] : [1, shape.Square.center_percent];
  const width = Math.min(100, (ratio / videoAspect) * 100);
  return { left: Math.min(100 - width, Math.max(0, center - width / 2)), width };
}

/** The size limit field: a whole number of MB from 1 up, else null. */
export function parseMegabytes(text: string): number | null {
  const n = Number(text.trim());
  return /^\d+$/.test(text.trim()) && n >= 1 && n <= 100_000 ? n : null;
}

/** "1:23.4" */
export function preciseClock(seconds: number): string {
  const tenths = Math.max(0, Math.round(seconds * 10));
  const whole = Math.floor(tenths / 10);
  return `${Math.floor(whole / 60)}:${String(whole % 60).padStart(2, "0")}.${tenths % 10}`;
}
