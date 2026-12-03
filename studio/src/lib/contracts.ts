// Mirrors the Rust types. Rust enums arrive as a string, or as { Variant: value }.

export type Phase =
  | "Idle"
  | "WaitingForGame"
  | "Buffering"
  | "Paused"
  | "Saving"
  | "PrivacyMasking"
  | "StoragePaused"
  | "Faulted";

export type AudioRoute = "Game" | "Microphone" | "VoiceChat" | "Music" | "System";

export interface HostStatus {
  phase: Phase;
  paused: boolean;
  buffered_seconds: number;
  capture_mode: "AutoGame" | "Window" | "Display";
  active_profile: string | null;
  storage: { free_bytes: number | null; reserve_bytes: number };
  audio_routes: AudioRoute[];
  revision: number;
  detail: string | null;
  /** Chords another program already holds, as text such as `Ctrl+Shift+F8`. */
  unavailable_hotkeys: string[];
  /** Seconds a session recording has run; null when none is running. */
  recording_seconds: number | null;
}

/** `status` is null while the recorder is not running. */
export interface Snapshot {
  status: HostStatus | null;
  replaySeconds: number;
  hotkeys: HotkeyBinding[];
}

export type CaptureMode = "AutoGame" | { Display: string } | { Window: string };
export type FocusPrivacy = "MaskVideoKeepMic" | "PauseCapture" | "Continue";

export type HotkeyAction = { SaveReplay: { seconds: number } } | "PauseResume" | "Marker" | "ToggleRecording";

export interface HotkeyBinding {
  keys: string;
  action: HotkeyAction;
}

export interface Settings {
  replay_seconds: number;
  frames_per_second: number;
  bitrate_bits_per_second: number;
  encoder: "PreferHardware" | "Cpu";
  capture: CaptureMode;
  focus_privacy: FocusPrivacy;
  reserve_bytes: number;
  microphone: boolean;
  system_audio: boolean;
  excluded_executables: string[];
  /** null is the native height. */
  output_height: number | null;
  codec: "H264" | "Hevc";
  microphone_device: string | null;
  output_device: string | null;
  separate_audio: boolean;
  voice_programs: string[];
  buffer: "Auto" | "Memory" | "Disk";
}

/** The presets the Rust side recommends. */
export type QualityPreset = "Low" | "Medium" | "High" | "Native";

export interface Overrides {
  replay_seconds: number | null;
  frames_per_second: number | null;
  bitrate_bits_per_second: number | null;
  microphone: boolean | null;
  system_audio: boolean | null;
  output_height: "Native" | { Height: number } | null;
}

export interface Profile {
  name: string;
  matcher: { FileName: string } | { ExactPath: string };
  overrides: Overrides;
}

export interface Config {
  schema_version: number;
  clip_root: string;
  defaults: Settings;
  profiles: Profile[];
  hotkeys: HotkeyBinding[];
  save_sound: boolean;
}

export interface Display {
  id: string;
  width: number;
  height: number;
  primary: boolean;
}

/** An audio endpoint Windows reports. Settings save `id`, which is what the recorder opens. */
export interface AudioDevice {
  id: string;
  name: string;
  input: boolean;
  default: boolean;
}

export interface Clip {
  path: string;
  name: string;
  game: string;
  bytes: number;
  modifiedMs: number;
  favorite: boolean;
  trashed: boolean;
}

export interface V2State {
  /** What an import would write, or null when this PC has no V2 settings. */
  found: { config: Config; notes: string[] } | null;
  canUndo: boolean;
}
