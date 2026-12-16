import { useEffect, useMemo, useRef, useState, type MouseEvent } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Clip } from "../lib/contracts";
import { clock, size, when } from "../lib/format";
import { between, cardName, nestEdits, olderThan, sessions, sessionTitle } from "../lib/library";
import { Viewer } from "./library/Viewer";

type Shelf = "All" | "Favorites" | "Trash";

const AGES: [number, string][] = [[7, "a week"], [30, "a month"], [90, "3 months"], [365, "a year"]];
type Sort = "Newest" | "Biggest";
const count = (n: number) => `${n} ${n === 1 ? "clip" : "clips"}`;

export function filterClips(clips: Clip[], shelf: Shelf, game: string, search: string): Clip[] {
  const wanted = search.trim().toLowerCase();
  return clips.filter(
    (clip) =>
      clip.trashed === (shelf === "Trash") &&
      (shelf !== "Favorites" || clip.favorite) &&
      (game === "" || clip.game === game) &&
      `${clip.name} ${clip.game}`.toLowerCase().includes(wanted),
  );
}

// Thumbnails are made one at a time. A clip whose thumbnail fails keeps its placeholder until the
// page is reloaded, so a broken clip is not retried on every scroll.
const thumbnails = new Map<string, string>();
const failedThumbnails = new Set<string>();
let thumbnailQueue: Promise<unknown> = Promise.resolve();

function thumbnailUrl(path: string): Promise<string> {
  const known = thumbnails.get(path);
  if (known !== undefined) return Promise.resolve(known);
  if (failedThumbnails.has(path)) return Promise.reject(new Error("no thumbnail"));
  const made = thumbnailQueue.then(() => api.thumbnail(path)).then(
    (file) => {
      const url = api.mediaUrl(file);
      thumbnails.set(path, url);
      return url;
    },
    (error: unknown) => {
      failedThumbnails.add(path);
      throw error;
    },
  );
  thumbnailQueue = made.catch(() => undefined);
  return made;
}

/** A card's still image. It asks for the thumbnail only once the card scrolls into view. */
function Thumb({ path }: { path: string }) {
  const frame = useRef<HTMLSpanElement>(null);
  const [src, setSrc] = useState<string | null>(() => thumbnails.get(path) ?? null);
  useEffect(() => {
    const node = frame.current;
    if (src || !node) return;
    let cancelled = false;
    let observer: IntersectionObserver | null = null;
    const load = () => {
      observer?.disconnect();
      thumbnailUrl(path).then(
        (url) => {
          if (!cancelled) setSrc(url);
        },
        () => undefined,
      );
    };
    if (typeof IntersectionObserver === "undefined") {
      load();
    } else {
      observer = new IntersectionObserver((entries) => {
        if (entries.some((entry) => entry.isIntersecting)) load();
      });
      observer.observe(node);
    }
    return () => {
      cancelled = true;
      observer?.disconnect();
    };
  }, [path, src]);
  return (
    <span className="thumb" ref={frame}>
      {src ? <img src={src} alt="" loading="lazy" /> : null}
    </span>
  );
}

/** One clip in the grid. The full name is its tooltip. */
const STEPS: Record<string, number> = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 };

function Card({ clip, pressed, withGame, edit, onClick, onOpen }: {
  clip: Clip;
  /** An edit listed under its original. */
  edit: boolean;
  pressed: boolean;
  /** Where nothing above the card names the game. */
  withGame: boolean;
  onClick: (e: MouseEvent<HTMLButtonElement>) => void;
  onOpen: () => void;
}) {
  const facts = [
    clip.editedFrom !== null ? "Edited" : null,
    withGame ? clip.game : null,
    clip.lengthMs === null ? null : clock(clip.lengthMs / 1000),
    when(clip.modifiedMs),
    size(clip.bytes),
  ];
  return (
    <li className={edit ? "edit" : undefined}>
      <button data-path={clip.path} aria-pressed={pressed} onClick={onClick} onDoubleClick={onOpen}>
        <Thumb path={clip.path} />
        <strong title={clip.name}>{cardName(clip)}</strong>
        <span>
          {clip.favorite ? "★ " : ""}
          {facts.filter((fact) => fact !== null).join(" · ")}
        </span>
      </button>
    </li>
  );
}

export function Library({ clips, run, onEdit, want, onWanted, saveKey, onShow }: {
  clips: Clip[];
  run: Run;
  /** The chord that saves a replay, or null. */
  saveKey: string | null;
  onEdit: (clip: Clip) => void;
  /** A clip to show as soon as it is listed. */
  want: string | null;
  onWanted: () => void;
  /** Opens a clip in the Library once it is listed: the new one after a quick trim. */
  onShow: (path: string) => void;
}) {
  const [shelf, setShelf] = useState<Shelf>("All");
  const [game, setGame] = useState("");
  const [search, setSearch] = useState("");
  const [selected, setSelected] = useState<string | null>(null);
  // Clips picked with Ctrl, Shift or Select, to do one thing to all of them.
  const [picked, setPicked] = useState<ReadonlySet<string>>(new Set());
  const [anchor, setAnchor] = useState<string | null>(null);
  const [choosing, setChoosing] = useState(false);
  const [note, setNote] = useState<string | null>(null);
  const [sort, setSort] = useState<Sort>("Newest");
  const [emptying, setEmptying] = useState(false);
  const games = useMemo(() => [...new Set(clips.map((c) => c.game))].sort(), [clips]);
  const shown = filterClips(clips, shelf, game, search);
  const current = shown.find((clip) => clip.path === selected) ?? null;
  const groups = sort === "Newest" ? sessions(nestEdits(shown)) : null;
  // Every card in the order it is shown: for the arrow keys and Shift-click.
  const order = groups
    ? groups.flatMap((s) => s.items.flatMap((item) => [item.clip, ...item.edits]))
    : [...shown].sort((a, b) => b.bytes - a.bytes);
  const trashed = clips.filter((clip) => clip.trashed);
  const trashBytes = trashed.reduce((sum, clip) => sum + clip.bytes, 0);
  // Picked clips still shown; a filter may have hidden some since.
  const chosen = order.filter((clip) => picked.has(clip.path)).map((clip) => clip.path);
  const click = (clip: Clip, e: MouseEvent) => {
    const from = anchor ?? selected;
    if (e.shiftKey && from !== null) {
      setPicked(new Set(between(order.map((c) => c.path), from, clip.path)));
    } else if (e.ctrlKey || e.metaKey || choosing) {
      setPicked((now) => {
        const next = new Set(now);
        if (!next.delete(clip.path)) next.add(clip.path);
        return next;
      });
      setAnchor(clip.path);
    } else {
      setPicked(new Set());
      setAnchor(clip.path);
      setSelected(clip.path);
      setNote(null);
      return;
    }
    // Several clips: the viewer of one closes.
    setSelected(null);
    setNote(null);
  };
  const forAll = (what: (path: string) => Promise<void>, done: string) =>
    run(async () => {
      const failed = new Map<string, unknown>();
      for (const path of chosen) {
        try {
          await what(path);
        } catch (error) {
          failed.set(path, error);
        }
      }
      setPicked(new Set(failed.keys()));
      setNote(null);
      if (failed.size > 0) throw failed.values().next().value;
    }, done);
  const pickOlder = (days: number, words: string) => {
    const found = olderThan(shown, days, Date.now());
    setPicked(new Set(found));
    setSelected(null);
    setNote(found.length === 0
      ? `No clips older than ${words}, apart from favorites.`
      : `Picked ${count(found.length)} older than ${words}. Favorites are left out.`);
  };
  const pickShelf = (name: Shelf) => {
    setShelf(name);
    setPicked(new Set());
    setNote(null);
  };
  const card = (clip: Clip, edit = false) => (
    <Card key={clip.path} clip={clip} edit={edit} withGame={groups === null} pressed={selected === clip.path || picked.has(clip.path)}
      onClick={(e) => click(clip, e)} onOpen={() => !clip.trashed && onEdit(clip)} />
  );

  useEffect(() => {
    const clip = want === null ? undefined : clips.find((c) => c.path === want);
    if (!clip) return;
    setShelf(clip.trashed ? "Trash" : "All");
    setGame("");
    setSearch("");
    setSelected(clip.path);
    onWanted();
  }, [want, clips, onWanted]);

  // Arrow keys move between cards, unless a field or the player has the keys.
  const keys = useRef<(e: KeyboardEvent) => void>(() => undefined);
  keys.current = (e) => {
    const step = STEPS[e.key];
    if (step === undefined || order.length === 0) return;
    const target = e.target as HTMLElement;
    if (/INPUT|SELECT|TEXTAREA|VIDEO/.test(target.tagName ?? "") || target.closest?.("[role=slider], .quick")) return;
    e.preventDefault();
    const at = order.findIndex((clip) => clip.path === selected);
    const next = order[at < 0 ? 0 : Math.min(order.length - 1, Math.max(0, at + step))];
    setSelected(next.path);
    setAnchor(next.path);
    setPicked(new Set());
    // The viewer stays in view; the card only takes the focus.
    document.querySelectorAll<HTMLElement>("[data-path]").forEach((card) => {
      if (card.dataset.path === next.path) card.focus({ preventScroll: true });
    });
  };
  useEffect(() => {
    const on = (e: KeyboardEvent) => keys.current(e);
    window.addEventListener("keydown", on);
    return () => window.removeEventListener("keydown", on);
  }, []);

  return (
    <div className="library">
      <header>
        <h1>Library</h1>
        <div className="filters">
          <div role="group" aria-label="Shelf" className="shelves">
            {(["All", "Favorites", "Trash"] as const).map((name) => (
              <button key={name} aria-pressed={shelf === name} onClick={() => pickShelf(name)}>
                {name}
              </button>
            ))}
          </div>
          <select aria-label="Game" value={game} onChange={(e) => setGame(e.target.value)}>
            <option value="">Every game</option>
            {games.map((name) => (
              <option key={name}>{name}</option>
            ))}
          </select>
          <select aria-label="Sort" value={sort} onChange={(e) => setSort(e.target.value as Sort)}>
            <option value="Newest">Newest</option>
            <option value="Biggest">Biggest</option>
          </select>
          <input type="search" aria-label="Search clips" placeholder="Search clips" value={search}
            onChange={(e) => setSearch(e.target.value)} />
          <button aria-pressed={choosing} onClick={() => setChoosing((on) => !on)}>Select</button>
          {shelf !== "Trash" && (
            <select aria-label="Select clips older than, except favorites" value=""
              onChange={(e) => {
                const age = AGES.find(([days]) => String(days) === e.target.value);
                if (age) pickOlder(...age);
              }}>
              <option value="">Select older than…</option>
              {AGES.map(([days, words]) => <option key={days} value={days}>{words}</option>)}
            </select>
          )}
        </div>
      </header>

      {(chosen.length > 0 || note) && (
        <div className="picked" role="group" aria-label="Picked clips">
          {note && <p className="note">{note}</p>}
          {chosen.length > 0 && (
            <>
              <span>{chosen.length} selected</span>
              {shelf === "Trash" ? (
                <button className="primary" onClick={() => forAll(api.restore, `${count(chosen.length)} restored.`)}>Restore</button>
              ) : (
                <button onClick={() => forAll(api.trash, `${count(chosen.length)} moved to the trash. You can restore them.`)}>
                  Move to trash
                </button>
              )}
              <button onClick={() => { setPicked(new Set()); setNote(null); }}>Clear</button>
            </>
          )}
        </div>
      )}

      {shelf === "Trash" && trashed.length > 0 && (
        <div className="actions">
          <span className="note">{count(trashed.length)}, {size(trashBytes)}</span>
          <button onClick={() => setEmptying(true)}>Empty trash</button>
        </div>
      )}
      {emptying && (
        <div className="leave" role="alertdialog" aria-label="Empty the trash?">
          <p>Move {count(trashed.length)} ({size(trashBytes)}) to the Windows Recycle Bin? You can still get them back from there.</p>
          <div className="actions">
            <button onClick={() => setEmptying(false)}>Cancel</button>
            <button className="primary" onClick={() => {
              setEmptying(false);
              void run(() => api.emptyTrash(), "The trash is empty. The clips are in the Windows Recycle Bin.");
            }}>
              Move to the Recycle Bin
            </button>
          </div>
        </div>
      )}

      {current && <Viewer key={current.path} clip={current} run={run} onEdit={onEdit} onRenamed={setSelected} onShow={onShow} />}

      {shown.length === 0 ? (
        <p className="empty">
          {shelf === "Trash" ? "The trash is empty."
            : saveKey ? `No clips here yet. Save a replay with ${saveKey}.`
              : "No clips here yet. Set a save key in Settings."}
        </p>
      ) : (
        groups ? groups.map((session) => (
          <section key={`${session.game} ${session.startMs}`} className="session">
            <h2>{sessionTitle(session)}</h2>
            <ul className="grid">
              {session.items.flatMap((item) => [card(item.clip), ...item.edits.map((e) => card(e, true))])}
            </ul>
          </section>
        )) : <ul className="grid">{order.map((clip) => card(clip))}</ul>
      )}
    </div>
  );
}
