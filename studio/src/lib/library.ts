// What the Library shows, worked out from the clip list alone.
import type { Clip, HotkeyBinding } from "./contracts";
import { hourMinute, longDay } from "./format";

/** A clip with the edits made from it. */
export interface Item {
  clip: Clip;
  edits: Clip[];
}

const folderOf = (path: string) => path.slice(0, path.lastIndexOf("\\"));

/** Puts each edit under its original when the original is in the list too; the order is kept. */
export function nestEdits(clips: Clip[]): Item[] {
  // Only a clip that is not itself an edit takes edits, so a chain, a cycle or a clip that names
  // itself stays at the top level and every clip is listed once. Windows paths ignore case.
  const items = new Map(clips.map((clip) => [clip.path.toLowerCase(), { clip, edits: [] as Clip[] }]));
  const original = (clip: Clip) => {
    if (clip.editedFrom === null) return undefined;
    const found = items.get(`${folderOf(clip.path)}\\${clip.editedFrom}`.toLowerCase());
    return found && found.clip !== clip && found.clip.editedFrom === null ? found : undefined;
  };
  for (const clip of clips) original(clip)?.edits.push(clip);
  return clips.filter((clip) => !original(clip)).map((clip) => items.get(clip.path.toLowerCase())!);
}

/** The save time Naddle puts in a new clip's name, after the game ("session " for a long recording). */
const SAVED_AT = /^(session )?\d{4}-\d\d-\d\d \d\d-\d\d-\d\d/;

/** The name on a card: without the game the folder already names, and "Replay" or "Recording" for the save time. */
export function cardName(clip: Clip): string {
  const rest = clip.name.startsWith(`${clip.game} `) ? clip.name.slice(clip.game.length + 1) : clip.name;
  return rest.replace(SAVED_AT, (_saved, session?: string) => (session ? "Recording" : "Replay"));
}

/** Clips of one game less than this far apart are one play session. */
const SESSION_GAP_MS = 30 * 60_000;

export interface Session {
  game: string;
  startMs: number;
  endMs: number;
  items: Item[];
}

/** Play sessions, newest first. Edits count where their original is. */
export function sessions(items: Item[]): Session[] {
  const all: Session[] = [];
  const open = new Map<string, Session>();
  for (const item of [...items].sort((a, b) => b.clip.modifiedMs - a.clip.modifiedMs)) {
    const { game, modifiedMs } = item.clip;
    const last = open.get(game);
    if (last && last.startMs - modifiedMs < SESSION_GAP_MS) {
      last.items.push(item);
      last.startMs = modifiedMs;
    } else {
      const session = { game, startMs: modifiedMs, endMs: modifiedMs, items: [item] };
      open.set(game, session);
      all.push(session);
    }
  }
  return all;
}

/** "Tuesday 8 Dec · Valorant · 21:02-23:40 · 14 clips". */
export function sessionTitle(session: Session, now = Date.now()): string {
  const count = session.items.reduce((n, item) => n + 1 + item.edits.length, 0);
  const [from, to] = [hourMinute(session.startMs), hourMinute(session.endMs)];
  const times = from === to ? from : `${from}-${to}`;
  return `${longDay(session.startMs, now)} · ${session.game} · ${times} · ${count} ${count === 1 ? "clip" : "clips"}`;
}

/** The paths from one card to another, in screen order; just `to` when `from` is gone. */
export function between(order: string[], from: string, to: string): string[] {
  const [a, b] = [order.indexOf(from), order.indexOf(to)].sort((x, y) => x - y);
  return a < 0 ? [to] : order.slice(a, b + 1);
}

const DAY_MS = 86_400_000;

/** Paths of the clips saved more than `days` ago, favorites left out. */
export function olderThan(clips: Clip[], days: number, now: number): string[] {
  return clips.filter((clip) => !clip.favorite && now - clip.modifiedMs > days * DAY_MS).map((clip) => clip.path);
}

/** The first save key's keys and seconds; null when none saves a replay. */
export function saveKeyOf(hotkeys: HotkeyBinding[]): { keys: string; seconds: number } | null {
  for (const { action, keys } of hotkeys) {
    if (typeof action === "object" && "SaveReplay" in action) return { keys, seconds: action.SaveReplay.seconds };
  }
  return null;
}

/** The keys of the first save key, for hints; null when none saves a replay. */
export function saveKey(hotkeys: HotkeyBinding[]): string | null {
  return saveKeyOf(hotkeys)?.keys ?? null;
}
