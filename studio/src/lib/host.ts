// The only way the page reaches the computer: named commands handled by the Rust side.
import { convertFileSrc, invoke } from "@tauri-apps/api/core";
import type { Clip, Config, Display, Snapshot } from "./contracts";
import { demoApi } from "./demo";

export interface Api {
  status(): Promise<Snapshot>;
  startRecorder(): Promise<void>;
  saveReplay(seconds: number): Promise<void>;
  setPaused(paused: boolean): Promise<void>;
  settings(): Promise<Config>;
  saveSettings(config: Config): Promise<void>;
  displays(): Promise<Display[]>;
  clips(): Promise<Clip[]>;
  setFavorite(path: string, favorite: boolean): Promise<void>;
  trash(path: string): Promise<void>;
  restore(path: string): Promise<void>;
  reveal(path: string): Promise<void>;
  trim(path: string, start: number, end: number): Promise<string>;
  mediaUrl(path: string): string;
}

const tauriApi: Api = {
  status: () => invoke("get_status"),
  startRecorder: () => invoke("start_recorder"),
  saveReplay: (seconds) => invoke("save_replay", { seconds }),
  setPaused: (paused) => invoke("set_paused", { paused }),
  settings: () => invoke("get_settings"),
  saveSettings: (config) => invoke("save_settings", { config }),
  displays: () => invoke("list_displays"),
  clips: () => invoke("list_clips"),
  setFavorite: (path, favorite) => invoke("set_favorite", { path, favorite }),
  trash: (path) => invoke("trash_clip", { path }),
  restore: (path) => invoke("restore_clip", { path }),
  reveal: (path) => invoke("reveal_clip", { path }),
  trim: (path, start, end) => invoke("trim_clip", { path, start, end }),
  mediaUrl: (path) => convertFileSrc(path),
};

// A browser without the desktop shell (design work and tests) gets sample data.
export const api: Api = "__TAURI_INTERNALS__" in window ? tauriApi : demoApi();
