// What the Library shows, worked out from the clip list alone.
import type { Clip } from "./contracts";

/** A clip with the edits made from it. */
export interface Item {
  clip: Clip;
  edits: Clip[];
}

const folderOf = (path: string) => path.slice(0, path.lastIndexOf("\\"));

/** Puts each edit under its original when the original is in the list too; the order is kept. */
export function nestEdits(clips: Clip[]): Item[] {
  const items = new Map(clips.map((clip) => [clip.path, { clip, edits: [] as Clip[] }]));
  const original = (clip: Clip) =>
    clip.editedFrom === null ? undefined : items.get(`${folderOf(clip.path)}\\${clip.editedFrom}`);
  for (const clip of clips) original(clip)?.edits.push(clip);
  return clips.filter((clip) => !original(clip)).map((clip) => items.get(clip.path)!);
}

/** The save time Naddle puts in a new clip's name, after the game ("session " for a long recording). */
const SAVED_AT = /^(session )?\d{4}-\d\d-\d\d \d\d-\d\d-\d\d/;

/** The name on a card: without the game the folder already names, and "Replay" or "Recording" for the save time. */
export function cardName(clip: Clip): string {
  const rest = clip.name.startsWith(`${clip.game} `) ? clip.name.slice(clip.game.length + 1) : clip.name;
  return rest.replace(SAVED_AT, (_saved, session?: string) => (session ? "Recording" : "Replay"));
}
