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

/** Rust enum: "Game" or { Programs: [...] } and so on. A null device is the Windows default. */
export type ChannelSource = "Game" | { Programs: string[] } | { Output: string | null } | { Input: string | null };

/** One recorded channel, a setting. An empty list in Settings means Automatic. */
export interface AudioChannel {
  name: string;
  source: ChannelSource;
  record: boolean;
  in_mix: boolean;
  /** 0 to 200. */
  volume_percent: number;
  /** -500 to 500; edited on the Advanced tab. */
  delay_ms: number;
  voice: boolean;
}

/** 0 is -60 dBFS, 100 is 0 dBFS. */
export interface ChannelStatus {
  name: string;
  record: boolean;
  level_percent: number;
}

export const MAX_CHANNELS = 8;

export interface HostStatus {
  phase: Phase;
  paused: boolean;
  buffered_seconds: number;
  capture_mode: "AutoGame" | "Window" | "Display";
  active_profile: string | null;
  storage: { free_bytes: number | null; reserve_bytes: number };
  channels: ChannelStatus[];
  revision: number;
  detail: string | null;
  /** Chords another program already holds, as text such as `Ctrl+Shift+F8`. */
  unavailable_hotkeys: string[];
  /** Seconds a session recording has run; null when none is running. */
  recording_seconds: number | null;
  /** Why opt-in voice clipping could not run, if any. */
  voice_clip_error?: string | null;
  /** The recorder asking to show a clip (a click on "Clip saved"); a new id is a new request. Null path: the Library. */
  show_clip?: { id: number; path: string | null } | null;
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

/** Mic clean-up; all off by default. gate_open_db -80..-10, gain_db -20..30. */
export interface VoiceSettings {
  noise_suppression: boolean;
  gate: boolean;
  gate_open_db: number;
  gain_db: number;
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
  /** The first running one is the Music track of Automatic with separate tracks. None named: no Music track. */
  music_programs: string[];
  buffer: "Auto" | "Memory" | "Disk";
  /** Empty is Automatic. */
  channels: AudioChannel[];
  voice: VoiceSettings;
  show_cursor: boolean;
  rate_control: "Variable" | "Steady";
  /** 1, 2 or 4. */
  keyframe_seconds: number;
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
  hide_overlay: boolean;
}

export interface Profile {
  name: string;
  matcher: { FileName: string } | { ExactPath: string };
  overrides: Overrides;
}

export type Corner = "TopLeft" | "TopRight" | "BottomLeft" | "BottomRight";

export interface OverlaySettings {
  enabled: boolean;
  dot: boolean;
  messages: boolean;
  corner: Corner;
  /** Opens and closes the panel. null is no panel. */
  panel_hotkey: string | null;
}

export interface UpdateSettings {
  /** Offer alpha and beta versions too. On by default. */
  test_versions: boolean;
}

export interface VoiceClipPhrase {
  phrase: string;
  seconds: number;
}

export interface VoiceAutoNameSettings {
  enabled: boolean;
  max_chars: number;
  stop_phrase: string;
  timeout_seconds: number;
}

export interface VoiceClipSettings {
  enabled: boolean;
  phrases: VoiceClipPhrase[];
  auto_name: VoiceAutoNameSettings;
}

/** A newer Naddle on GitHub. `notes` are shown as plain text. */
export interface UpdateInfo {
  version: string;
  notes: string;
}

export interface Config {
  schema_version: number;
  clip_root: string;
  defaults: Settings;
  profiles: Profile[];
  hotkeys: HotkeyBinding[];
  /** Set once the long-recording key was offered to an older file; keep it as it is. */
  record_key_offered: boolean;
  save_sound: boolean;
  /** 0 to 100. */
  save_sound_volume: number;
  /** The sound chosen with "Choose your own sound…", kept beside the settings. */
  own_save_sound: boolean;
  /** Oldest clips that are not favorites go to the Recycle Bin above this. null is off. */
  storage_limit_gb: number | null;
  overlay: OverlaySettings;
  updates: UpdateSettings;
  voice_clip: VoiceClipSettings;
  /** The editor's Save as as it was last used; the next edit starts the same way. */
  edit_choices: EditChoices;
  /** True only on a fresh install, until the first-start card has run. */
  welcome_pending: boolean;
  /** True for settings from before 0.10, until the note about Voice clipping has been handled. */
  addons_note_pending: boolean;
}

export interface AddonInfo { installed: boolean; version: string | null; current: boolean }
export interface AddonsInfo { voice: AddonInfo }

export interface Display {
  id: string;
  name: string;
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
  /** How long it plays, once Naddle has read it. */
  lengthMs: number | null;
  /** The file name of the clip this one was edited from, in the same folder. */
  editedFrom: string | null;
}

export interface V2State {
  /** What an import would write, or null when this PC has no V2 settings. */
  found: { config: Config; notes: string[] } | null;
  canUndo: boolean;
}

export interface ClipTrack {
  name: string;
  in_mix: boolean;
  volume_percent: number;
}

export interface ClipDetails {
  seconds: number;
  /** Times (seconds) where the video can be cut without re-encoding. */
  keyframes: number[];
  has_mix: boolean;
  tracks: ClipTrack[];
}

export interface TrackPreview {
  file: string;
  /** 20 a second, 0 to 100. */
  peaks: number[];
}

export interface KeepRange {
  start: number;
  end: number;
}

export interface TrackEdit {
  volume_percent: number;
  in_mix: boolean;
  muted: boolean;
  clean_voice: boolean;
  /** Both sides into the middle. */
  mono: boolean;
  /** -100 (left only) to 100 (right only). */
  balance: number;
}

export type Shape = "Original" | { Vertical: { center_percent: number } } | { Square: { center_percent: number } };
export type EditOutput = "Copy" | { Share: { height: number; shape: Shape; max_megabytes: number | null } };

export interface EditRequest {
  keep: KeepRange[];
  tracks: TrackEdit[];
  output: EditOutput;
}

/** Mirrors naddle-core's `EditChoices`. */
export interface EditChoices {
  /** A smaller file for sharing rather than a full quality copy. */
  share: boolean;
  /** The biggest shared file in MB; null is no limit. */
  max_megabytes: number | null;
  /** 1080, 720 or 480. */
  height: number;
}
