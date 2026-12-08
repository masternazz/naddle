import { useEffect, useLayoutEffect, useMemo, useRef, useState, type ReactNode } from "react";
import { clock } from "../../lib/format";
import { gaps, partIndexAt, preciseClock, visibleTicks, type Part } from "../../lib/timeline";
import { Waveform } from "./Waveform";

export interface Row {
  key: string;
  name: string;
  peaks: ArrayLike<number> | null;
  dim: boolean;
  /** Said on the strip itself, for example while a preview is still being made. */
  status: string | null;
  controls: ReactNode;
}

const ROW_HEIGHT = 56;

/** Ruler, kept parts and one waveform per channel, sharing one horizontal scroll and zoom. */
export function Timeline({ duration, parts, markers, copyLines, playhead, following, zoom, rows, onSeek, onEdgeKey, onDragStart, onDrag, onDragEnd }: {
  duration: number;
  parts: Part[];
  markers: number[];
  /** Where a full quality copy really starts, or null when the export is exact. */
  copyLines: number[] | null;
  playhead: number;
  following: boolean;
  zoom: number;
  rows: Row[];
  onSeek: (t: number) => void;
  onEdgeKey: (index: number, edge: "start" | "end", t: number) => void;
  onDragStart: () => void;
  onDrag: (index: number, edge: "start" | "end", t: number) => void;
  onDragEnd: () => void;
}) {
  const scroller = useRef<HTMLDivElement>(null);
  const inner = useRef<HTMLDivElement>(null);
  const [view, setView] = useState(600);
  const [left, setLeft] = useState(0);

  useLayoutEffect(() => {
    const node = scroller.current;
    if (!node) return;
    const measure = () => setView(Math.max(200, node.clientWidth));
    measure();
    if (typeof ResizeObserver === "undefined") return;
    const watcher = new ResizeObserver(measure);
    watcher.observe(node);
    return () => watcher.disconnect();
  }, []);

  const pps = (view / Math.max(duration, 0.1)) * zoom;
  const content = view * zoom;
  const from = left / pps;
  const removed = useMemo(() => gaps(parts, duration), [parts, duration]);
  const ticks = visibleTicks(from, from + view / pps, pps);

  // Zooming keeps the left edge's time where it was, as far as the new width allows.
  const kept = useRef(from);
  kept.current = from;
  useLayoutEffect(() => {
    if (scroller.current) scroller.current.scrollLeft = kept.current * pps;
  }, [zoom]); // eslint-disable-line react-hooks/exhaustive-deps
  // While playing, the view follows the playhead.
  useEffect(() => {
    const node = scroller.current;
    const x = playhead * pps;
    if (following && node && (x < node.scrollLeft || x > node.scrollLeft + view)) node.scrollLeft = Math.max(0, x - view * 0.1);
  }, [playhead, following, pps, view]);

  const timeAt = (clientX: number) => {
    const box = inner.current?.getBoundingClientRect();
    return Math.min(duration, Math.max(0, (clientX - (box?.left ?? 0)) / pps));
  };
  // Pressing on the ruler, the lane or a strip seeks, and dragging keeps seeking. The playhead
  // lets the pointer through, so it is dragged the same way.
  const scrubbing = useRef(false);
  const scrub = {
    onPointerDown: (e: React.PointerEvent<HTMLDivElement>) => {
      if ((e.target as HTMLElement).closest("[data-handle], [data-marker]")) return;
      e.currentTarget.setPointerCapture?.(e.pointerId);
      scrubbing.current = true;
      onSeek(timeAt(e.clientX));
    },
    onPointerMove: (e: React.PointerEvent<HTMLDivElement>) => {
      if (scrubbing.current) onSeek(timeAt(e.clientX));
    },
    onPointerUp: () => void (scrubbing.current = false),
    onPointerCancel: () => void (scrubbing.current = false),
  };
  const current = partIndexAt(parts, playhead);

  return (
    <div className="tl" ref={scroller} style={{ overflowX: zoom === 1 ? "hidden" : "auto" }} onScroll={(e) => setLeft(e.currentTarget.scrollLeft)}>
      <div className="tl-in" ref={inner} style={{ width: content }}>
        <div className="ruler" {...scrub}>
          {ticks.map((t) => (
            <span key={t} className="tick-label" style={{ left: t * pps }}>{pps >= 8 && t % 1 !== 0 ? preciseClock(t) : clock(t)}</span>
          ))}
          {markers.filter((at) => at <= duration).map((at) => (
            <button key={at} type="button" data-marker className="tick" aria-label={`Marker at ${clock(at)}`}
              style={{ left: at * pps }} onClick={() => onSeek(at)} />
          ))}
        </div>
        <div className="lane" {...scrub}>
          {removed.map((gap) => (
            <span key={gap.start} className="gap" title="Removed" style={{ left: gap.start * pps, width: (gap.end - gap.start) * pps }} />
          ))}
          {parts.map((p, i) => (
            <span key={i} className={`part${i === current ? " current" : ""}`} style={{ left: p.start * pps, width: (p.end - p.start) * pps }} />
          ))}
          {copyLines?.map((at) => (
            <span key={at} className="early" title="A full quality copy starts here" style={{ left: at * pps }} />
          ))}
          {parts.map((p, i) =>
            (["start", "end"] as const).map((edge) => (
              <Handle key={`${i}-${edge}`} index={i} edge={edge} at={p[edge]} x={p[edge] * pps} duration={duration}
                timeAt={timeAt} onKey={onEdgeKey} onStart={onDragStart} onDrag={onDrag} onEnd={onDragEnd} />
            )),
          )}
        </div>
        {rows.map((row) => (
          <div key={row.key} className="trow" role="group" aria-label={row.name}>
            <div className="strip" style={{ width: view, height: ROW_HEIGHT }} {...scrub}>
              <Waveform peaks={row.peaks} from={from} pxPerSecond={pps} width={view} height={ROW_HEIGHT} removed={removed}
                dim={row.dim} label={`${row.name} sound`} />
              {row.status && <span className="strip-status">{row.status}</span>}
            </div>
            <div className="rcontrols" style={{ width: view }}>{row.controls}</div>
          </div>
        ))}
        <span className="playhead" style={{ left: playhead * pps }} />
      </div>
    </div>
  );
}

/** One end of a kept part: drag with the mouse, or arrow keys for 0.1 s and Shift for 1 s. */
function Handle({ index, edge, at, x, duration, timeAt, onKey, onStart, onDrag, onEnd }: {
  index: number;
  edge: "start" | "end";
  at: number;
  x: number;
  duration: number;
  timeAt: (clientX: number) => number;
  onKey: (index: number, edge: "start" | "end", t: number) => void;
  onStart: () => void;
  onDrag: (index: number, edge: "start" | "end", t: number) => void;
  onEnd: () => void;
}) {
  const dragging = useRef(false);
  const label = `${edge === "start" ? "Start" : "End"} of part ${index + 1}`;
  return (
    <span role="slider" tabIndex={0} data-handle className={`handle ${edge}`} aria-label={label} aria-orientation="horizontal"
      aria-valuemin={0} aria-valuemax={duration} aria-valuenow={at} aria-valuetext={preciseClock(at)} style={{ left: x }}
      onPointerDown={(e) => {
        e.currentTarget.setPointerCapture?.(e.pointerId);
        dragging.current = true;
        onStart();
      }}
      onPointerMove={(e) => {
        if (dragging.current) onDrag(index, edge, timeAt(e.clientX));
      }}
      onPointerUp={() => {
        if (!dragging.current) return;
        dragging.current = false;
        onEnd();
      }}
      onPointerCancel={() => {
        if (!dragging.current) return;
        dragging.current = false;
        onEnd();
      }}
      onKeyDown={(e) => {
        const step = e.shiftKey ? 1 : 0.1;
        if (e.key !== "ArrowLeft" && e.key !== "ArrowRight") return;
        e.preventDefault();
        e.stopPropagation();
        onKey(index, edge, at + (e.key === "ArrowLeft" ? -step : step));
      }} />
  );
}
