import { useEffect, useMemo, useRef, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Clip } from "../lib/contracts";
import { ago, clock, size } from "../lib/format";

type Shelf = "All" | "Favorites" | "Trash";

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

export function Library({ clips, run }: { clips: Clip[]; run: Run }) {
  const [shelf, setShelf] = useState<Shelf>("All");
  const [game, setGame] = useState("");
  const [search, setSearch] = useState("");
  const [selected, setSelected] = useState<string | null>(null);
  const games = useMemo(() => [...new Set(clips.map((c) => c.game))].sort(), [clips]);
  const shown = filterClips(clips, shelf, game, search);
  const current = shown.find((clip) => clip.path === selected) ?? null;

  return (
    <div className="library">
      <header>
        <h1>Library</h1>
        <div className="filters">
          <div role="group" aria-label="Shelf" className="shelves">
            {(["All", "Favorites", "Trash"] as const).map((name) => (
              <button key={name} aria-pressed={shelf === name} onClick={() => setShelf(name)}>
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
          <input type="search" aria-label="Search clips" placeholder="Search clips" value={search}
            onChange={(e) => setSearch(e.target.value)} />
        </div>
      </header>

      {current && <Viewer key={current.path} clip={current} run={run} />}

      {shown.length === 0 ? (
        <p className="empty">
          {shelf === "Trash" ? "The trash is empty." : "No clips here yet. Save a replay with Ctrl+Shift+F8."}
        </p>
      ) : (
        <ul className="grid">
          {shown.map((clip) => (
            <li key={clip.path}>
              <button aria-pressed={selected === clip.path} onClick={() => setSelected(clip.path)}>
                <Thumb path={clip.path} />
                <strong>{clip.name}</strong>
                <span>
                  {clip.favorite ? "★ " : ""}
                  {clip.game} · {ago(clip.modifiedMs)} · {size(clip.bytes)}
                </span>
              </button>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}

function Viewer({ clip, run }: { clip: Clip; run: Run }) {
  const video = useRef<HTMLVideoElement>(null);
  const [duration, setDuration] = useState(0);
  const [start, setStart] = useState(0);
  const [end, setEnd] = useState(0);
  const [markers, setMarkers] = useState<number[]>([]);
  const seek = (to: number) => {
    if (video.current) video.current.currentTime = to;
  };
  useEffect(() => {
    api.clipMarkers(clip.path).then(setMarkers, () => setMarkers([]));
  }, [clip.path]);

  return (
    <section className="viewer" aria-label={clip.name}>
      <video ref={video} src={api.mediaUrl(clip.path) || undefined} controls
        onLoadedMetadata={(e) => {
          setDuration(e.currentTarget.duration);
          setEnd(e.currentTarget.duration);
        }} />
      {markers.length > 0 && <p className="note">Markers: {markers.map(clock).join(", ")}</p>}
      <div className="tools">
        <h2>{clip.name}</h2>
        {!clip.trashed && duration > 0 && (
          <fieldset className="trim">
            <legend>Trim</legend>
            <label>
              Start {clock(start)}
              <input type="range" min={0} max={duration} step={0.1} value={start}
                onChange={(e) => {
                  const to = Math.min(Number(e.target.value), end - 1);
                  setStart(Math.max(0, to));
                  seek(to);
                }} />
            </label>
            <label>
              End {clock(end)}
              <input type="range" min={0} max={duration} step={0.1} value={end}
                onChange={(e) => {
                  const to = Math.max(Number(e.target.value), start + 1);
                  setEnd(Math.min(duration, to));
                  seek(to);
                }} />
            </label>
            {markers.length > 0 && (
              <div className="ticks">
                {markers.filter((at) => at <= duration).map((at) => (
                  <button key={at} type="button" className="tick" aria-label={`Marker at ${clock(at)}`}
                    style={{ left: `${(at / duration) * 100}%` }} onClick={() => seek(at)} />
                ))}
              </div>
            )}
            <button disabled={start <= 0 && end >= duration}
              onClick={() => run(() => api.trim(clip.path, start, end), "Saved the trimmed copy.")}>
              Save trimmed copy
            </button>
            <p className="note">The original stays. The cut starts at the nearest earlier keyframe.</p>
          </fieldset>
        )}
        <div className="actions">
          {clip.trashed ? (
            <button className="primary" onClick={() => run(() => api.restore(clip.path), "Clip restored.")}>
              Restore
            </button>
          ) : (
            <>
              <button aria-pressed={clip.favorite}
                onClick={() => run(() => api.setFavorite(clip.path, !clip.favorite))}>
                {clip.favorite ? "★ Favorite" : "☆ Favorite"}
              </button>
              <button onClick={() => run(() => api.copy(clip.path), "Copied. Paste it in Discord or Explorer.")}>
                Copy
              </button>
              <button onClick={() => run(() => api.reveal(clip.path))}>Show in folder</button>
              <button onClick={() => run(() => api.trash(clip.path), "Moved to the trash. You can restore it.")}>
                Move to trash
              </button>
            </>
          )}
        </div>
      </div>
    </section>
  );
}
