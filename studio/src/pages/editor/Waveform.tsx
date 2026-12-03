import { useEffect, useRef } from "react";
import { reducePeaks, type Part } from "../../lib/timeline";

export const PEAKS_PER_SECOND = 20;

/**
 * One channel's sound as a canvas as wide as the screen shows, not as wide as the clip: it draws only the
 * stretch that starts at `from`, one column per pixel, and redraws only when one of its inputs changes.
 */
export function Waveform({ peaks, from, pxPerSecond, width, height, removed, dim, label }: {
  peaks: ArrayLike<number> | null;
  from: number;
  pxPerSecond: number;
  width: number;
  height: number;
  /** The removed stretches, drawn over the sound. */
  removed: Part[];
  dim: boolean;
  label: string;
}) {
  const canvas = useRef<HTMLCanvasElement>(null);
  useEffect(() => {
    const node = canvas.current;
    const g = node?.getContext("2d");
    if (!node || !g || width <= 0) return;
    const scale = window.devicePixelRatio || 1;
    node.width = Math.round(width * scale);
    node.height = Math.round(height * scale);
    g.setTransform(scale, 0, 0, scale, 0, 0);
    const css = getComputedStyle(node);
    g.clearRect(0, 0, width, height);
    g.fillStyle = css.getPropertyValue("--surface-0") || "#0c1119";
    g.fillRect(0, 0, width, height);
    const middle = height / 2;
    if (peaks) {
      g.fillStyle = (dim ? css.getPropertyValue("--muted") : css.getPropertyValue("--ready")) || "#4fd08a";
      const columns = reducePeaks(peaks, PEAKS_PER_SECOND, from, pxPerSecond, width);
      for (let x = 0; x < columns.length; x++) {
        const half = Math.max(columns[x] > 0 ? 1 : 0, (columns[x] / 100) * middle);
        g.fillRect(x, middle - half, 1, half * 2);
      }
    }
    // Removed parts: the sound is struck out so every row agrees with the timeline.
    g.fillStyle = css.getPropertyValue("--surface-1") || "#121925";
    g.globalAlpha = 0.85;
    for (const gap of removed) {
      const x0 = Math.max(0, (gap.start - from) * pxPerSecond);
      const x1 = Math.min(width, (gap.end - from) * pxPerSecond);
      if (x1 > x0) g.fillRect(x0, 0, x1 - x0, height);
    }
    g.globalAlpha = 1;
  }, [peaks, from, pxPerSecond, width, height, removed, dim]);
  return <canvas ref={canvas} role="img" aria-label={label} style={{ width, height }} />;
}
