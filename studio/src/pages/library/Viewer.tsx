import { useEffect, useRef, useState } from "react";
import type { Run } from "../../App";
import { api } from "../../lib/host";
import type { Clip } from "../../lib/contracts";
import { clock } from "../../lib/format";

/** The chosen clip: play it, name it, and what can be done with it. */
export function Viewer({ clip, run, onEdit, onRenamed }: {
  clip: Clip;
  run: Run;
  onEdit: (clip: Clip) => void;
  /** The clip's new path after a rename. */
  onRenamed: (path: string) => void;
}) {
  const box = useRef<HTMLElement>(null);
  const video = useRef<HTMLVideoElement>(null);
  const [markers, setMarkers] = useState<number[]>([]);
  /** The text in the name field while renaming; null when not renaming. */
  const [naming, setNaming] = useState<string | null>(null);
  useEffect(() => {
    api.clipMarkers(clip.path).then(setMarkers, () => setMarkers([]));
  }, [clip.path]);

  // Opened far down the grid, the viewer must still be seen.
  // A block body: WebView2 returns a promise from scrollIntoView, and React would call it on unmount.
  useEffect(() => {
    box.current?.scrollIntoView?.({ block: "nearest" });
  }, []);

  // F2 renames, as in Explorer, unless a text field has the keys.
  const keys = useRef<(e: KeyboardEvent) => void>(() => undefined);
  keys.current = (e) => {
    if (e.key !== "F2" || clip.trashed || /INPUT|SELECT|TEXTAREA/.test((e.target as HTMLElement).tagName ?? "")) return;
    e.preventDefault();
    setNaming(clip.name);
  };
  useEffect(() => {
    const on = (e: KeyboardEvent) => keys.current(e);
    window.addEventListener("keydown", on);
    return () => window.removeEventListener("keydown", on);
  }, []);

  const rename = async () => {
    const name = (naming ?? "").trim();
    if (name === "" || name === clip.name) {
      setNaming(null);
      return;
    }
    let renamed = "";
    if (await run(async () => void (renamed = await api.rename(clip.path, name)))) {
      setNaming(null);
      onRenamed(renamed);
    }
  };

  return (
    <section ref={box} className="viewer" aria-label={clip.name}>
      <video ref={video} src={api.mediaUrl(clip.path) || undefined} controls />
      {markers.length > 0 && (
        <div className="markers" role="group" aria-label="Markers">
          <span className="note">Markers</span>
          {markers.map((at) => (
            <button key={at} onClick={() => {
              if (video.current) video.current.currentTime = at;
            }}>
              {clock(at)}
            </button>
          ))}
        </div>
      )}
      <div className="tools">
        {naming === null ? (
          <h2>{clip.name}</h2>
        ) : (
          <input aria-label="Clip name" autoFocus value={naming} maxLength={100}
            onFocus={(e) => e.currentTarget.select()}
            onChange={(e) => setNaming(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "Enter") void rename();
              else if (e.key === "Escape") setNaming(null);
            }} />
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
              <button className="primary" onClick={() => onEdit(clip)}>Edit</button>
              <button onClick={() => setNaming(clip.name)}>Rename</button>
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
