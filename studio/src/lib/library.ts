// What the Library shows, worked out from the clip list alone.
import type { Clip } from "./contracts";

/** The save time Naddle puts in a new clip's name, after the game ("session " for a long recording). */
const SAVED_AT = /^(session )?\d{4}-\d\d-\d\d \d\d-\d\d-\d\d/;

/** The name on a card: without the game the folder already names, and "Replay" or "Recording" for the save time. */
export function cardName(clip: Clip): string {
  const rest = clip.name.startsWith(`${clip.game} `) ? clip.name.slice(clip.game.length + 1) : clip.name;
  return rest.replace(SAVED_AT, (_saved, session?: string) => (session ? "Recording" : "Replay"));
}
