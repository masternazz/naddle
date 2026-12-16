// The only way the page reaches the computer: named commands handled by the Rust side.
import { Channel, convertFileSrc, invoke } from "@tauri-apps/api/core";
import type { AddonsInfo, AudioDevice, ChannelStatus, Clip, ClipDetails, Config, Display, EditChoices, EditRequest, TrackPreview, QualityPreset, Snapshot, UpdateInfo, V2State, VoiceSettings } from "./contracts";
import { demoApi } from "./demo";

export interface Api {
  status(): Promise<Snapshot>;
  /** Light: only asks the Host for its channel levels. */
  channelLevels(): Promise<ChannelStatus[]>;
  startRecorder(): Promise<void>;
  saveReplay(seconds: number): Promise<void>;
  setPaused(paused: boolean): Promise<void>;
  startRecording(): Promise<void>;
  stopRecording(): Promise<void>;
  settings(): Promise<Config>;
  saveSettings(config: Config): Promise<void>;
  displays(): Promise<Display[]>;
  audioDevices(): Promise<AudioDevice[]>;
  /** File names of the programs Windows lists as playing sound now, as its volume mixer does. Local. */
  playingPrograms(): Promise<string[]>;
  runningPrograms(): Promise<string[]>;
  pickFolder(start: string): Promise<string | null>;
  clipMarkers(path: string): Promise<number[]>;
  recommendedQuality(): Promise<QualityPreset>;
  clips(): Promise<Clip[]>;
  /** The clip Studio was started to show (`--clip`), once; else null. */
  startClip(): Promise<string | null>;
  setFavorite(path: string, favorite: boolean): Promise<void>;
  trash(path: string): Promise<void>;
  restore(path: string): Promise<void>;
  /** Moves everything in the trash to the Windows Recycle Bin. */
  emptyTrash(): Promise<void>;
  /** Gives the clip a new name and returns its new path. */
  rename(path: string, name: string): Promise<string>;
  reveal(path: string): Promise<void>;
  clipDetails(path: string): Promise<ClipDetails>;
  trackPreview(path: string, track: number, cleanVoice: boolean, mono: boolean): Promise<TrackPreview>;
  /** Writes a new clip and gives its path. Progress runs from 0 to 1. */
  exportEdit(path: string, request: EditRequest, onProgress: (done: number) => void): Promise<string>;
  cancelEdit(): Promise<void>;
  /** Empties the preview files. */
  closeEditor(): Promise<void>;
  /** Remembers the editor's Save as for the next edit. */
  saveEditChoices(choices: EditChoices): Promise<void>;
  thumbnail(path: string): Promise<string>;
  copy(path: string): Promise<void>;
  v2State(): Promise<V2State>;
  v2Import(): Promise<void>;
  v2Undo(): Promise<void>;
  /** Listens for 3 seconds and gives the level (dB) the gate should open at. null is the Windows default mic. */
  measureNoise(device: string | null, voice: VoiceSettings): Promise<number>;
  getAutostart(): Promise<boolean>;
  setAutostart(on: boolean): Promise<void>;
  /** Plays the sound of a saved clip: the person's own (`own`) or the built-in one. */
  playSaveSound(volumePercent: number, own: boolean): Promise<void>;
  /** Checks a WAV file and keeps a copy beside the settings. Rejects with a plain message. */
  chooseSaveSound(bytes: Uint8Array): Promise<void>;
  mediaUrl(path: string): string;
  /** This Naddle's version. Local; no network. */
  version(): Promise<string>;
  /** Asks GitHub; null when this is the newest. Only the Check for updates button calls it. */
  checkUpdate(testVersions: boolean): Promise<UpdateInfo | null>;
  /** Downloads and checks the setup, starts it and closes Naddle. Progress runs from 0 to 1. */
  installUpdate(version: string, onProgress: (done: number) => void): Promise<void>;
  /** What is installed. Local; no network. */
  addons(): Promise<AddonsInfo>;
  /** Downloads and checks the add-on. Progress runs from 0 to 1. Does not change the settings. */
  installAddon(name: "voice", onProgress: (done: number) => void): Promise<void>;
  removeAddon(name: "voice"): Promise<void>;
}

const tauriApi: Api = {
  status: () => invoke("get_status"),
  channelLevels: () => invoke("channel_levels"),
  startRecorder: () => invoke("start_recorder"),
  saveReplay: (seconds) => invoke("save_replay", { seconds }),
  setPaused: (paused) => invoke("set_paused", { paused }),
  startRecording: () => invoke("start_recording"),
  stopRecording: () => invoke("stop_recording"),
  settings: () => invoke("get_settings"),
  saveSettings: (config) => invoke("save_settings", { config }),
  displays: () => invoke("list_displays"),
  audioDevices: () => invoke("list_audio_devices"),
  playingPrograms: () => invoke("playing_programs"),
  runningPrograms: () => invoke("running_programs"),
  pickFolder: (start) => invoke("pick_folder", { start }),
  clipMarkers: (path) => invoke("clip_markers", { path }),
  recommendedQuality: () => invoke("recommended_quality"),
  clips: () => invoke("list_clips"),
  startClip: () => invoke("start_clip"),
  setFavorite: (path, favorite) => invoke("set_favorite", { path, favorite }),
  trash: (path) => invoke("trash_clip", { path }),
  restore: (path) => invoke("restore_clip", { path }),
  emptyTrash: () => invoke("empty_trash"),
  rename: (path, name) => invoke("rename_clip", { path, name }),
  reveal: (path) => invoke("reveal_clip", { path }),
  clipDetails: (path) => invoke("clip_details", { path }),
  trackPreview: (path, track, cleanVoice, mono) => invoke("track_preview", { path, track, cleanVoice, mono }),
  exportEdit: (path, request, onProgress) => {
    const channel = new Channel<number>();
    channel.onmessage = onProgress;
    return invoke("export_edit", { path, request, onProgress: channel });
  },
  cancelEdit: () => invoke("cancel_edit"),
  closeEditor: () => invoke("close_editor"),
  saveEditChoices: (choices) => invoke("save_edit_choices", { choices }),
  thumbnail: (path) => invoke("thumbnail", { path }),
  copy: (path) => invoke("copy_clip", { path }),
  v2State: () => invoke("v2_state"),
  v2Import: () => invoke("v2_import"),
  v2Undo: () => invoke("v2_undo"),
  measureNoise: (device, voice) => invoke("measure_noise", { device, voice }),
  getAutostart: () => invoke("get_autostart"),
  setAutostart: (on) => invoke("set_autostart", { on }),
  playSaveSound: (volumePercent, own) => invoke("play_save_sound", { volumePercent, own }),
  chooseSaveSound: (bytes) => invoke("choose_save_sound", { bytes: Array.from(bytes) }),
  mediaUrl: (path) => convertFileSrc(path),
  version: () => invoke("app_version"),
  checkUpdate: (testVersions) => invoke("check_update", { testVersions }),
  installUpdate: (version, onProgress) => {
    const channel = new Channel<number>();
    channel.onmessage = onProgress;
    return invoke("install_update", { version, onProgress: channel });
  },
  addons: () => invoke("addons"),
  installAddon: (name, onProgress) => {
    const channel = new Channel<number>();
    channel.onmessage = onProgress;
    return invoke("install_addon", { name, onProgress: channel });
  },
  removeAddon: (name) => invoke("remove_addon", { name }),
};

// A browser without the desktop shell (design work and tests) gets sample data.
export const api: Api = "__TAURI_INTERNALS__" in window ? tauriApi : demoApi();
