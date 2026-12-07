// Live preview of an edit: the video is muted and every sound track plays from its own audio element
// through a Web Audio gain and a gain per side for the balance. The video is the clock. A track that is a little off plays slightly faster or
// slower until it fits: a jump would be heard, and on a slow PC each jump costs the time it wins, so jumping
// alone never catches up. Removed parts are skipped on every animation frame while playing.
import { nextKept, type Part } from "./timeline";

export interface PreviewTrack {
  id: number;
  /** The preview file, or null while it is still being made. */
  url: string | null;
  /** 0 to 2. */
  level: number;
  /** -100 (left only) to 100 (right only). */
  balance: number;
  /** False when muted or not in the mix: no element is kept for it. */
  audible: boolean;
}

const DRIFT = 0.04;
/** Further off than this only a jump helps, at most one a second. */
const JUMP = 0.4;

/**
 * What to do with a track that is `behind` seconds behind the video and plays at `rate`: jump, or the rate to
 * play at. `fresh` is right after Play or a cut, when tracks start at slightly different moments: one jump there
 * is not noticed.
 */
export function follow(behind: number, rate: number, fresh = false): "jump" | number {
  const off = Math.abs(behind);
  if (off > (fresh ? DRIFT : JUMP)) return "jump";
  // Once it is being corrected it goes on until it really fits, so the rate does not flicker.
  if (off < 0.01 || (rate === 1 && off <= DRIFT)) return 1;
  return 1 + Math.max(-0.05, Math.min(0.05, behind / 2));
}

interface Voice {
  el: HTMLAudioElement;
  /** When it last jumped, so a slow PC is not asked to jump again before it could. 0: not since Play or a cut. */
  jumped: number;
  url: string;
  gain: GainNode | null;
  sides: [GainNode, GainNode] | null;
}

/** The gain of the left and the right side, as the export applies it. */
export function sideGains(balance: number): [number, number] {
  const b = Math.max(-100, Math.min(100, balance)) / 100;
  return [1 - Math.max(0, b), 1 + Math.min(0, b)];
}

export class Preview {
  private voices = new Map<number, Voice>();
  private levels = new Map<number, { level: number; balance: number }>();
  private ctx: AudioContext | null = null;
  private frame = 0;
  private playing = false;
  private parts: Part[] = [];

  constructor(private video: HTMLVideoElement, private onTime: (t: number) => void, private onEnd: () => void) {
    video.muted = true;
  }

  get isPlaying() {
    return this.playing;
  }

  setParts(parts: Part[]) {
    this.parts = parts;
  }

  /** With no usable preview at all the video's own sound is better than silence. */
  setVideoSound(on: boolean) {
    this.video.muted = !on;
  }

  setTracks(tracks: PreviewTrack[]) {
    const wanted = new Set(tracks.filter((t) => t.audible && t.url).map((t) => t.id));
    for (const id of [...this.voices.keys()]) if (!wanted.has(id)) this.drop(id);
    for (const t of tracks) {
      if (!wanted.has(t.id)) continue;
      this.levels.set(t.id, { level: t.level, balance: t.balance });
      let voice = this.voices.get(t.id);
      if (!voice) {
        const el = new Audio();
        el.crossOrigin = "anonymous"; // before src, or Web Audio would play silence
        el.preload = "auto";
        el.preservesPitch = false; // a few percent for a moment is not heard; time stretching is
        voice = { el, jumped: 0, url: "", gain: null, sides: null };
        this.voices.set(t.id, voice);
      }
      if (voice.url !== t.url) {
        voice.url = t.url!;
        voice.el.src = t.url!;
        this.align(voice.el);
        if (this.playing) voice.el.play()?.catch(() => undefined);
      }
      this.wire(voice);
      this.level(t.id, voice);
    }
  }

  play() {
    if (this.playing) return;
    if (!this.ctx && typeof AudioContext !== "undefined") {
      try {
        this.ctx = new AudioContext(); // after the user's first press, as browsers require
      } catch {
        this.ctx = null;
      }
    }
    void this.ctx?.resume();
    for (const [id, voice] of this.voices) {
      this.wire(voice);
      this.level(id, voice);
    }
    const start = nextKept(this.parts, this.video.currentTime) ?? this.parts[0]?.start ?? 0;
    this.video.currentTime = start;
    this.playing = true;
    this.video.play()?.catch(() => this.stop());
    for (const voice of this.voices.values()) {
      const { el } = voice;
      voice.jumped = 0;
      this.align(el);
      el.play()?.catch(() => undefined);
    }
    this.frame = requestAnimationFrame(this.tick);
  }

  pause() {
    this.stop();
  }

  seek(t: number) {
    this.video.currentTime = t;
    for (const { el } of this.voices.values()) this.align(el);
    this.onTime(t);
  }

  dispose() {
    this.stop();
    for (const id of [...this.voices.keys()]) this.drop(id);
    void this.ctx?.close().catch(() => undefined);
    this.ctx = null;
    this.video.pause();
  }

  private stop() {
    this.playing = false;
    cancelAnimationFrame(this.frame);
    this.video.pause();
    for (const { el } of this.voices.values()) el.pause();
  }

  private tick = () => {
    if (!this.playing) return;
    const now = this.video.currentTime;
    const keep = nextKept(this.parts, now);
    if (keep === null || this.video.ended) {
      this.stop();
      this.onEnd();
      return;
    }
    if (keep !== now) {
      this.video.currentTime = keep;
      for (const voice of this.voices.values()) {
        this.align(voice.el);
        voice.jumped = 0;
      }
    }
    const clock = performance.now();
    for (const voice of this.voices.values()) {
      const { el } = voice;
      if (el.seeking || this.video.seeking || el.readyState < 3) continue;
      const next = follow(this.video.currentTime - el.currentTime, el.playbackRate, voice.jumped === 0);
      if (next !== "jump") el.playbackRate = next;
      else if (clock - voice.jumped > 1000) {
        voice.jumped = clock;
        this.align(el);
      }
    }
    this.onTime(this.video.currentTime);
    this.frame = requestAnimationFrame(this.tick);
  };

  private align(el: HTMLAudioElement) {
    try {
      el.currentTime = this.video.currentTime;
    } catch {
      // No data yet: the next frame tries again.
    }
  }

  private wire(voice: Voice) {
    if (!this.ctx || voice.gain) return;
    const source = this.ctx.createMediaElementSource(voice.el);
    voice.gain = this.ctx.createGain();
    const split = this.ctx.createChannelSplitter(2);
    const merge = this.ctx.createChannelMerger(2);
    voice.sides = [this.ctx.createGain(), this.ctx.createGain()];
    source.connect(voice.gain).connect(split);
    voice.sides.forEach((side, n) => {
      split.connect(side, n);
      side.connect(merge, 0, n);
    });
    merge.connect(this.ctx.destination);
    voice.el.volume = 1;
  }

  private level(id: number, voice: Voice) {
    const { level, balance } = this.levels.get(id) ?? { level: 1, balance: 0 };
    if (voice.gain) voice.gain.gain.value = level;
    else voice.el.volume = Math.min(1, level); // no Web Audio: cannot go louder than the file, or balance
    sideGains(balance).forEach((gain, n) => voice.sides && (voice.sides[n].gain.value = gain));
  }

  private drop(id: number) {
    const voice = this.voices.get(id);
    if (!voice) return;
    voice.el.pause();
    voice.gain?.disconnect();
    voice.sides?.forEach((side) => side.disconnect());
    voice.el.removeAttribute("src");
    voice.el.load();
    this.voices.delete(id);
    this.levels.delete(id);
  }
}
