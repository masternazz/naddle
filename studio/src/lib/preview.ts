// Live preview of an edit: the video is muted and every sound track plays from its own audio element
// through a Web Audio gain. The video is the clock; a track further than DRIFT from it is pulled back,
// and removed parts are skipped on every animation frame while playing.
import { nextKept, type Part } from "./timeline";

export interface PreviewTrack {
  id: number;
  /** The preview file, or null while it is still being made. */
  url: string | null;
  /** 0 to 2. */
  level: number;
  /** False when muted or not in the mix: no element is kept for it. */
  audible: boolean;
}

const DRIFT = 0.04;

interface Voice {
  el: HTMLAudioElement;
  url: string;
  gain: GainNode | null;
}

export class Preview {
  private voices = new Map<number, Voice>();
  private levels = new Map<number, number>();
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
      this.levels.set(t.id, t.level);
      let voice = this.voices.get(t.id);
      if (!voice) {
        const el = new Audio();
        el.crossOrigin = "anonymous"; // before src, or Web Audio would play silence
        el.preload = "auto";
        voice = { el, url: "", gain: null };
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
    for (const { el } of this.voices.values()) {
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
    if (keep !== now) this.video.currentTime = keep;
    for (const { el } of this.voices.values()) {
      if (Math.abs(el.currentTime - this.video.currentTime) > DRIFT) this.align(el);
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
    source.connect(voice.gain).connect(this.ctx.destination);
    voice.el.volume = 1;
  }

  private level(id: number, voice: Voice) {
    const level = this.levels.get(id) ?? 1;
    if (voice.gain) voice.gain.gain.value = level;
    else voice.el.volume = Math.min(1, level); // no Web Audio: cannot go louder than the file
  }

  private drop(id: number) {
    const voice = this.voices.get(id);
    if (!voice) return;
    voice.el.pause();
    voice.gain?.disconnect();
    voice.el.removeAttribute("src");
    voice.el.load();
    this.voices.delete(id);
    this.levels.delete(id);
  }
}
