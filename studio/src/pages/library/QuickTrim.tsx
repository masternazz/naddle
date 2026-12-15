import { useEffect, useRef, useState } from "react";
import type { Run } from "../../App";
import { api } from "../../lib/host";
import type { Clip, ClipDetails } from "../../lib/contracts";
import { clock } from "../../lib/format";
import { buildRequest, copyNote, earlyStarts, keptSeconds, setEdge, unchangedTracks, type Part } from "../../lib/timeline";
import { AfterSave } from "../editor/AfterSave";
import { Timeline } from "../editor/Timeline";

/** Cuts the start and the end of a clip from the Library: one part, two handles, and a full quality copy with every
 * track as it is. The same request and export as the editor. */
export function QuickTrim({ clip, run, playhead, onSeek, onShow }: {
  clip: Clip;
  run: Run;
  /** Where the viewer's video is, in seconds. */
  playhead: number;
  onSeek: (t: number) => void;
  /** Opens a clip in the Library. */
  onShow: (path: string) => void;
}) {
  const [details, setDetails] = useState<ClipDetails | null>(null);
  const [problem, setProblem] = useState<string | null>(null);
  const [parts, setParts] = useState<Part[]>([]);
  const [markers, setMarkers] = useState<number[]>([]);
  const [progress, setProgress] = useState<number | null>(null);
  const [saved, setSaved] = useState<string | null>(null);
  const gone = useRef(false);
  const busy = useRef(false);

  useEffect(() => {
    gone.current = false;
    api.clipDetails(clip.path).then(
      (d) => {
        if (gone.current) return;
        setDetails(d);
        setParts([{ start: 0, end: d.seconds }]);
      },
      (error) => {
        if (!gone.current) setProblem(`This clip cannot be trimmed: ${String(error)}`);
      },
    );
    api.clipMarkers(clip.path).then((m) => {
      if (!gone.current) setMarkers(m);
    }, () => undefined);
    return () => {
      gone.current = true;
      if (busy.current) void api.cancelEdit();
    };
  }, [clip.path]);

  const duration = details?.seconds ?? 0;
  const move = (i: number, edge: "start" | "end", to: number) => {
    const next = setEdge(parts, i, edge, to, duration);
    setParts(next);
    onSeek(next[i][edge]);
  };
  const trimmed = parts.length > 0 && (parts[0].start > 0 || parts[0].end < duration);

  const save = async () => {
    if (!details) return;
    busy.current = true;
    setProgress(0);
    setSaved(null);
    // A failure, or Cancel, is said in the message line.
    await run(async () => {
      try {
        const path = await api.exportEdit(clip.path, buildRequest(parts, unchangedTracks(details), "Copy"), (done) => setProgress(done));
        if (!gone.current) setSaved(path);
      } finally {
        busy.current = false;
        if (!gone.current) setProgress(null);
      }
    });
  };

  return (
    <section className="quick" aria-label="Quick trim">
      {problem ? (
        <p className="taken" role="alert">{problem}</p>
      ) : !details ? (
        <p className="note" role="status">Opening {clip.name}…</p>
      ) : (
        <>
          <Timeline duration={duration} parts={parts} markers={markers} copyLines={earlyStarts(parts, details.keyframes)}
            playhead={playhead} following={false} zoom={1} rows={[]} onSeek={onSeek} onEdgeKey={move}
            onDragStart={() => undefined} onDrag={move} onDragEnd={() => undefined} />
          <p className="note">Keeping {clock(keptSeconds(parts))} of {clock(duration)}. {copyNote(parts, details.keyframes)}</p>
          {progress !== null ? (
            <div className="saving">
              <progress max={1} value={progress} aria-label="Saving" />
              <span className="note">Saving… {Math.round(progress * 100)}%</span>
              <button onClick={() => void api.cancelEdit()}>Cancel</button>
            </div>
          ) : (
            <div className="actions">
              <button className="primary" disabled={!trimmed} onClick={() => void save()}>Save trimmed</button>
            </div>
          )}
          {saved && <AfterSave original={clip.path} saved={saved} run={run} onShow={onShow} unsaved={false} />}
        </>
      )}
    </section>
  );
}
