import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState, type CSSProperties } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Clip, ClipDetails, EditOutput, Shape, TrackEdit } from "../lib/contracts";
import { clock } from "../lib/format";
import { Preview } from "../lib/preview";
import {
  SHARE_HEIGHTS, ZOOMS, buildRequest, commit, copyNote, cropBox, earlyStarts, endAt, keptSeconds, parseMegabytes, partIndexAt, preciseClock,
  redo, removePart, replace, setEdge, settle, split, startAt, startHistory, undo, unchangedTracks, type History, type Part,
} from "../lib/timeline";
import { AfterSave } from "./editor/AfterSave";
import { Timeline, type Row } from "./editor/Timeline";

type Made = { url: string; peaks: Uint8Array } | { failed: string };
type Doc = { parts: Part[]; tracks: TrackEdit[] };
type Kind = "Original" | "Vertical" | "Square";

const asset = (path: string) => api.mediaUrl(path);
const balanceText = (b: number) => (b === 0 ? "Centre" : b < 0 ? `Left ${-b}` : `Right ${b}`);

export function Editor({ clip, run, onBack, onDirty, onShow }: {
  clip: Clip;
  run: Run;
  onBack: () => void;
  /** Tells the page whether leaving would lose edits. */
  onDirty: (dirty: boolean) => void;
  /** Opens a clip in the Library. */
  onShow: (path: string) => void;
}) {
  const [details, setDetails] = useState<ClipDetails | null>(null);
  const [problem, setProblem] = useState<string | null>(null);
  const [markers, setMarkers] = useState<number[]>([]);
  const [history, setHistory] = useState<History<Doc>>(() => startHistory({ parts: [], tracks: [] }));
  const [baseline, setBaseline] = useState("");
  const [t, setT] = useState(0);
  const [playing, setPlaying] = useState(false);
  const [zoom, setZoom] = useState(0);
  const [aspect, setAspect] = useState(16 / 9);
  const [made, setMade] = useState<Record<string, Made>>({});
  /** Tracks whose More is open. */
  const [more, setMore] = useState<ReadonlySet<number>>(new Set());

  const [kind, setKind] = useState<"copy" | "share">("copy");
  const [shapeKind, setShapeKind] = useState<Kind>("Original");
  const [center, setCenter] = useState(50);
  const [height, setHeight] = useState(1080);
  const [megabytes, setMegabytes] = useState("20");
  const [progress, setProgress] = useState<number | null>(null);
  const [saveError, setSaveError] = useState<string | null>(null);
  const [saved, setSaved] = useState<string | null>(null);

  const video = useRef<HTMLVideoElement>(null);
  const preview = useRef<Preview | null>(null);
  const { parts, tracks } = history.present;
  const docRef = useRef(history.present);
  docRef.current = history.present;
  const dragBase = useRef<Doc | null>(null);
  const sliderBase = useRef<Doc | null>(null);
  const cancelled = useRef(false);
  const busy = useRef(false);
  const asked = useRef(new Set<string>());
  const gone = useRef(false);
  const queue = useRef<Promise<void>>(Promise.resolve());

  // --- Loading ---
  useEffect(() => {
    gone.current = false;
    api.clipDetails(clip.path).then(
      (d) => {
        if (gone.current) return;
        const initial = unchangedTracks(d);
        const whole = [{ start: 0, end: d.seconds }];
        setDetails(d);
        setHistory(startHistory({ parts: whole, tracks: initial }));
        setBaseline(JSON.stringify({ parts: whole, tracks: initial }));
      },
      (error) => !gone.current && setProblem(`This clip cannot be opened for editing: ${String(error)}`),
    );
    api.clipMarkers(clip.path).then((m) => !gone.current && setMarkers(m), () => undefined);
    // The next edit starts with the Save as of the last one.
    api.settings().then((config) => {
      if (gone.current) return;
      const last = config.edit_choices;
      setKind(last.share ? "share" : "copy");
      setMegabytes(last.max_megabytes === null ? "" : String(last.max_megabytes));
      setHeight(SHARE_HEIGHTS.includes(last.height) ? last.height : 1080);
    }, () => undefined);
    return () => {
      gone.current = true;
      if (busy.current) void api.cancelEdit();
      void api.closeEditor();
    };
  }, [clip.path]);

  // --- Previews, one after another so a long session opens at once ---
  // Clean-up and mono need a file of their own; volume and balance are played by the page.
  const key = (track: number, clean: boolean, mono: boolean) => `${track}:${clean}:${mono}`;
  const want = useCallback(
    (track: number, clean: boolean, mono: boolean) => {
      const id = key(track, clean, mono);
      if (asked.current.has(id)) return;
      asked.current.add(id);
      queue.current = queue.current.then(async () => {
        if (gone.current) return;
        let result: Made;
        try {
          const r = await api.trackPreview(clip.path, track, clean, mono);
          result = { url: asset(r.file), peaks: Uint8Array.from(r.peaks) };
        } catch (error) {
          result = { failed: String(error) };
        }
        if (!gone.current) setMade((m) => ({ ...m, [id]: result }));
      });
    },
    [clip.path],
  );
  useEffect(() => {
    details?.tracks.forEach((_, i) => want(i, false, false));
  }, [details, want]);
  useEffect(() => {
    tracks.forEach((x, i) => (x.clean_voice || x.mono) && want(i, x.clean_voice, x.mono));
  }, [tracks, want]);

  const shown = (i: number) => {
    const clean = tracks[i]?.clean_voice ?? false;
    const mono = tracks[i]?.mono ?? false;
    const base = made[key(i, false, false)];
    const changed = clean || mono ? made[key(i, clean, mono)] : undefined;
    const use = changed && "url" in changed ? changed : base && "url" in base ? base : null;
    let status: string | null = null;
    if (base === undefined) status = "Preparing the preview…";
    else if ("failed" in base) status = `No preview for this channel. It is still saved. ${base.failed}`;
    else if ((clean || mono) && changed === undefined) status = clean ? "Cleaning up the voice…" : "Preparing the preview…";
    else if (changed && "failed" in changed)
      status = clean
        ? `No cleaned preview. The saved clip is still cleaned. ${changed.failed}`
        : `No mono preview. The saved clip is still mono. ${changed.failed}`;
    return { use, status };
  };
  const everyPreviewFailed = details !== null && details.tracks.length > 0 && details.tracks.every((_, i) => "failed" in (made[key(i, false, false)] ?? {}));

  // --- Playing ---
  useEffect(() => {
    if (!details || !video.current) return;
    const p = new Preview(video.current, setT, () => setPlaying(false));
    preview.current = p;
    return () => {
      p.dispose();
      preview.current = null;
    };
  }, [details]);
  useEffect(() => {
    preview.current?.setParts(parts);
  }, [parts, details]);
  useEffect(() => {
    preview.current?.setVideoSound(everyPreviewFailed);
  }, [everyPreviewFailed, details]);
  useEffect(() => {
    if (!details) return;
    preview.current?.setTracks(
      details.tracks.map((_, i) => {
        const edit = tracks[i];
        return {
          id: i,
          url: shown(i).use?.url ?? null,
          level: (edit?.volume_percent ?? 100) / 100,
          balance: edit?.balance ?? 0,
          audible: !!edit && !edit.muted && (edit.in_mix || !details.has_mix),
        };
      }),
    );
  }); // cheap, and it must follow every change of tracks and previews

  const seek = (to: number) => {
    const at = Math.min(details?.seconds ?? 0, Math.max(0, to));
    setT(at);
    preview.current?.seek(at);
  };
  const toggle = () => {
    const p = preview.current;
    if (!p) return;
    if (p.isPlaying) {
      p.pause();
      setPlaying(false);
    } else {
      p.play();
      setPlaying(true);
    }
  };

  // --- Cutting ---
  const duration = details?.seconds ?? 0;
  const edit = (next: Part[]) => setHistory((h) => (next === h.present.parts ? h : commit(h, { ...h.present, parts: next })));
  const here = partIndexAt(parts, t);
  const canSplit = split(parts, t) !== parts;
  const canRemove = parts.length > 1 && here >= 0;
  const canStart = startAt(parts, t) !== parts;
  const canEnd = endAt(parts, t) !== parts;
  const doSplit = () => edit(split(docRef.current.parts, t));
  const doRemove = () => canRemove && edit(removePart(docRef.current.parts, here));
  // Start here and End here: everything before or after the playhead goes.
  const doStart = () => edit(startAt(docRef.current.parts, t));
  const doEnd = () => edit(endAt(docRef.current.parts, t));
  const doUndo = () => setHistory(undo);
  const doRedo = () => setHistory(redo);
  const onEdgeKey = (i: number, edge: "start" | "end", to: number) => {
    const next = setEdge(docRef.current.parts, i, edge, to, duration);
    edit(next);
    seek(next[i][edge]);
  };
  const onDrag = (i: number, edge: "start" | "end", to: number) => {
    const next = setEdge(docRef.current.parts, i, edge, to, duration);
    docRef.current = { ...docRef.current, parts: next };
    setHistory((h) => replace(h, { ...h.present, parts: next }));
    seek(next[i][edge]);
  };

  const keys = useRef<(e: KeyboardEvent) => void>(() => undefined);
  keys.current = (e) => {
    const target = e.target as HTMLElement;
    if (e.ctrlKey || e.metaKey) {
      if (/INPUT|SELECT|TEXTAREA/.test(target.tagName)) return;
      const k = e.key.toLowerCase();
      if (k === "z") (e.preventDefault(), e.shiftKey ? doRedo() : doUndo());
      else if (k === "y") (e.preventDefault(), doRedo());
      return;
    }
    if (/INPUT|SELECT|TEXTAREA/.test(target.tagName) || target.getAttribute("role") === "slider") return;
    // A focused button keeps Space and Enter for itself; the other keys still reach the editor.
    if (target.tagName === "BUTTON" && (e.key === " " || e.key === "Enter")) return;
    if (e.key === " ") (e.preventDefault(), toggle());
    else if (e.key === "s" || e.key === "S") doSplit();
    else if (e.key === "Delete") doRemove();
    else if (e.key === "i" || e.key === "I" || e.key === "[") doStart();
    else if (e.key === "o" || e.key === "O" || e.key === "]") doEnd();
    else if (e.key === "ArrowLeft" || e.key === "ArrowRight") {
      e.preventDefault();
      seek(t + (e.key === "ArrowLeft" ? -1 : 1) * (e.shiftKey ? 1 : 0.1));
    }
  };
  useEffect(() => {
    const on = (e: KeyboardEvent) => keys.current(e);
    window.addEventListener("keydown", on);
    return () => window.removeEventListener("keydown", on);
  }, []);

  // --- Channels ---
  const withTrack = (d: Doc, i: number, patch: Partial<TrackEdit>): Doc => ({ ...d, tracks: d.tracks.map((x, at) => (at === i ? { ...x, ...patch } : x)) });
  const setTrack = (i: number, patch: Partial<TrackEdit>) => setHistory((h) => commit(h, withTrack(h.present, i, patch)));
  // A slider drag is one undo step, like a handle drag.
  const slide = (i: number, patch: Partial<TrackEdit>) => {
    sliderBase.current ??= docRef.current;
    setHistory((h) => replace(h, withTrack(h.present, i, patch)));
  };
  const endSlide = () => {
    const base = sliderBase.current;
    sliderBase.current = null;
    if (base) setHistory((h) => settle(h, base));
  };
  const toggleMore = (i: number) =>
    setMore((now) => {
      const next = new Set(now);
      if (!next.delete(i)) next.add(i);
      return next;
    });

  // --- Saving ---
  const shape: Shape = shapeKind === "Original" ? "Original" : shapeKind === "Vertical" ? { Vertical: { center_percent: center } } : { Square: { center_percent: center } };
  const limit = parseMegabytes(megabytes);
  const limitBad = megabytes.trim() !== "" && limit === null; // empty means no limit
  const output: EditOutput = kind === "copy" ? "Copy" : { Share: { height, shape, max_megabytes: limit } };
  const current = JSON.stringify({ parts, tracks });
  const dirty = details !== null && current !== baseline;
  // Layout effect: App reads this through a ref on the next click, so it must be set in the same commit as "Show clip".
  useLayoutEffect(() => {
    onDirty(dirty);
    return () => onDirty(false);
  }, [dirty, onDirty]);

  const save = async () => {
    busy.current = true;
    cancelled.current = false;
    setProgress(0);
    setSaveError(null);
    setSaved(null);
    // Remembered for the next edit; not being able to remember it does not stop the save.
    void api.saveEditChoices({ share: kind === "share", max_megabytes: limitBad ? 20 : limit, height }).catch(() => undefined);
    try {
      const path = await api.exportEdit(clip.path, buildRequest(parts, tracks, output), (done) => setProgress(done));
      if (gone.current) return;
      setBaseline(current);
      setSaved(path);
    } catch (error) {
      if (!gone.current) {
        setSaveError(
          cancelled.current
            ? "Cancelled. No clip was made. Your edits are still here."
            : `The clip was not saved: ${String(error)} Your edits are still here, so you can try again.`,
        );
      }
    } finally {
      busy.current = false;
      if (!gone.current) setProgress(null);
    }
  };
  const cancel = () => {
    cancelled.current = true;
    void api.cancelEdit();
  };

  // --- Drawing ---
  const lines = kind === "copy" && details ? earlyStarts(parts, details.keyframes) : null;
  const crop = cropBox(shape, aspect);
  const rows: Row[] = useMemo(
    () =>
      details
        ? details.tracks.map((track, i) => {
            const edit = tracks[i];
            const { use, status } = shown(i);
            return {
              key: String(i),
              name: track.name,
              peaks: use?.peaks ?? null,
              dim: !edit || edit.muted || (details.has_mix && !edit.in_mix),
              status,
              controls: !edit ? null : (
                <>
                  <strong className="rname">{track.name}</strong>
                  <label className="rvol">
                    Volume
                    <input type="range" min={0} max={200} step={5} value={edit.volume_percent}
                      onChange={(e) => slide(i, { volume_percent: Number(e.target.value) })}
                      onPointerUp={endSlide} onKeyUp={endSlide} onBlur={endSlide} />
                    <span>{edit.volume_percent}%</span>
                  </label>
                  <button aria-pressed={edit.muted} onClick={() => setTrack(i, { muted: !edit.muted })}>Mute</button>
                  <button aria-expanded={more.has(i)} onClick={() => toggleMore(i)}>More</button>
                  {more.has(i) && (
                    <>
                      {details.has_mix && (
                        <button aria-pressed={edit.in_mix} onClick={() => setTrack(i, { in_mix: !edit.in_mix })}>In mix</button>
                      )}
                      <button aria-pressed={edit.clean_voice} onClick={() => setTrack(i, { clean_voice: !edit.clean_voice })}>
                        Clean up voice
                      </button>
                      <select aria-label={`${track.name} stereo or mono`} value={edit.mono ? "mono" : "stereo"}
                        onChange={(e) => setTrack(i, { mono: e.target.value === "mono" })}>
                        <option value="stereo">Stereo</option>
                        <option value="mono">Mono: both ears</option>
                      </select>
                      <label className="rvol">
                        Balance
                        <input type="range" min={-100} max={100} step={5} value={edit.balance}
                          onChange={(e) => slide(i, { balance: Number(e.target.value) })}
                          onDoubleClick={() => setTrack(i, { balance: 0 })}
                          onPointerUp={endSlide} onKeyUp={endSlide} onBlur={endSlide} />
                        <span>{balanceText(edit.balance)}</span>
                      </label>
                    </>
                  )}
                  {edit.muted && <span className="note">Left out of the new clip.</span>}
                  {!edit.muted && details.has_mix && !edit.in_mix && <span className="note">Kept as its own track, not in the mix.</span>}
                  {!details.has_mix && details.tracks.length === 1 && (
                    <span className="note">This clip has one sound track, so these change all of its sound. Record with your own sound channels to change the microphone by itself.</span>
                  )}
                </>
              ),
            };
          })
        : [],
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [details, tracks, made, more],
  );

  if (problem) {
    return (
      <section className="editor">
        <button onClick={onBack}>Back to Library</button>
        <p className="taken" role="alert">{problem}</p>
      </section>
    );
  }
  if (!details) return <section className="editor"><p className="note" role="status">Opening {clip.name}…</p></section>;

  const saving = progress !== null;
  return (
    <section className="editor" aria-label={`Edit ${clip.name}`}>
      <header className="ed-head">
        <button onClick={onBack} disabled={saving}>Back to Library</button>
        <h1>{clip.name}</h1>
        <span className="note">Keeping {clock(keptSeconds(parts))} of {clock(duration)}</span>
      </header>

      <div className="ed-top">
        <div className="ed-left">
        <div className="stage">
          <div className="frame" style={{ "--aspect": aspect } as CSSProperties}>
            <video ref={video} src={asset(clip.path) || undefined} muted playsInline onClick={toggle}
              onLoadedMetadata={(e) => {
                const v = e.currentTarget;
                if (v.videoWidth && v.videoHeight) setAspect(v.videoWidth / v.videoHeight);
              }} />
            {crop && (
              <>
                <span className="shade" style={{ left: 0, width: `${crop.left}%` }} />
                <span className="shade" style={{ right: 0, width: `${100 - crop.left - crop.width}%` }} />
                <span className="cropbox" data-testid="crop" style={{ left: `${crop.left}%`, width: `${crop.width}%` }} />
              </>
            )}
          </div>
          <div className="playbar">
            <button onClick={toggle}>{playing ? "Pause (Space)" : "Play (Space)"}</button>
            <span className="clock">{preciseClock(t)} / {preciseClock(duration)}</span>
          </div>
        </div>
        <div className="toolbar" role="toolbar" aria-label="Cutting">
          <button onClick={doStart} disabled={!canStart}>Start here (I)</button>
          <button onClick={doEnd} disabled={!canEnd}>End here (O)</button>
          <button onClick={doSplit} disabled={!canSplit}>Split (S)</button>
          <button onClick={doRemove} disabled={!canRemove}>Remove part (Delete)</button>
          <button onClick={doUndo} disabled={history.past.length === 0}>Undo (Ctrl+Z)</button>
          <button onClick={doRedo} disabled={history.future.length === 0}>Redo (Ctrl+Y)</button>
          <span className="spacer" />
          <button onClick={() => setZoom((z) => Math.max(0, z - 1))} disabled={zoom === 0}>Zoom out</button>
          <button onClick={() => setZoom((z) => Math.min(ZOOMS.length - 1, z + 1))} disabled={zoom === ZOOMS.length - 1}>Zoom in</button>
          <button onClick={() => setZoom(0)} disabled={zoom === 0}>Fit</button>
        </div>
        </div>

        <fieldset className="saveas">
          <legend>Save as</legend>
          <label className="check">
            <input type="radio" name="kind" checked={kind === "copy"} onChange={() => setKind("copy")} />
            Full quality copy
          </label>
          <p className="note">{copyNote(parts, details.keyframes)}</p>
          <label className="check">
            <input type="radio" name="kind" checked={kind === "share"} onChange={() => setKind("share")} />
            Smaller file for sharing
          </label>
          {kind === "share" && (
            <div className="share">
              <div className="pair">
                <label>
                  Biggest file (MB)
                  <input inputMode="numeric" value={megabytes} onChange={(e) => setMegabytes(e.target.value)} aria-invalid={limitBad} />
                </label>
                <label>
                  Height
                  <select value={height} onChange={(e) => setHeight(Number(e.target.value))}>
                    {SHARE_HEIGHTS.map((h) => <option key={h} value={h}>{h}p</option>)}
                  </select>
                </label>
              </div>
              <p className="note">20 MB is Discord's free limit. Leave empty for no limit. The picture is cut exactly where you chose.</p>
              <div role="group" aria-label="Shape" className="shapes">
                {(["Original", "Vertical", "Square"] as const).map((name) => (
                  <button key={name} aria-pressed={shapeKind === name} aria-label={name === "Vertical" ? "Vertical 9:16" : name}
                    onClick={() => setShapeKind(name)}>
                    {name === "Vertical" ? "9:16" : name}
                  </button>
                ))}
              </div>
              {shapeKind !== "Original" && (
                <label>
                  Centre of the crop
                  <input type="range" min={0} max={100} value={center} onChange={(e) => setCenter(Number(e.target.value))} />
                </label>
              )}
            </div>
          )}
          {kind === "share" && limitBad && <p className="taken" role="alert">Type a whole number of MB, 1 or more, or leave it empty.</p>}
          {saving ? (
            <div className="saving">
              <progress max={1} value={progress ?? 0} aria-label="Saving" />
              <span className="note">Saving… {Math.round((progress ?? 0) * 100)}%</span>
              <button onClick={cancel}>Cancel</button>
            </div>
          ) : (
            <button className="primary" disabled={kind === "share" && limitBad} onClick={save}>Save as a new clip</button>
          )}
          <p className="note">The original is never changed.</p>
          {saveError && <p className="taken" role="alert">{saveError}</p>}
          {saved && (
            <AfterSave original={clip.path} saved={saved} run={run} onShow={onShow} unsaved={dirty}>
              <button onClick={() => run(() => api.copy(saved), "Copied. Paste it in Discord or Explorer.")}>Copy</button>
              <button onClick={() => setSaved(null)}>Keep editing</button>
            </AfterSave>
          )}
        </fieldset>
      </div>

      <Timeline duration={duration} parts={parts} markers={markers} copyLines={lines} playhead={t} following={playing} zoom={ZOOMS[zoom]}
        rows={rows} onSeek={seek} onEdgeKey={onEdgeKey}
        onDragStart={() => (dragBase.current = docRef.current)}
        onDrag={onDrag}
        onDragEnd={() => {
          const base = dragBase.current;
          dragBase.current = null;
          if (base) setHistory((h) => settle(h, base));
        }} />
    </section>
  );
}
