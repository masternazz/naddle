// Sample data for running the page in an ordinary browser. Never used in the desktop app.
import type { Clip, Config, Phase } from "./contracts";
import type { Api } from "./host";

export function demoApi(): Api {
  let phase: Phase = "Buffering";
  let recordingSince: number | null = null;
  let config: Config = {
    schema_version: 1,
    clip_root: "C:\\Users\\you\\Videos\\Naddle\\clips",
    defaults: {
      replay_seconds: 120,
      frames_per_second: 60,
      bitrate_bits_per_second: 20_000_000,
      encoder: "PreferHardware",
      capture: "AutoGame",
      focus_privacy: "MaskVideoKeepMic",
      reserve_bytes: 2 * 1024 ** 3,
      microphone: true,
      system_audio: true,
      excluded_executables: [],
      output_height: null,
      codec: "H264",
      microphone_device: null,
      output_device: null,
      separate_audio: true,
      voice_programs: ["Discord.exe", "DiscordPTB.exe", "DiscordCanary.exe", "Vesktop.exe", "ts3client_win64.exe", "TeamSpeak.exe", "mumble.exe"],
      buffer: "Auto",
    },
    profiles: [],
    hotkeys: [
      { keys: "Ctrl+Shift+F8", action: { SaveReplay: { seconds: 30 } } },
      { keys: "Ctrl+Shift+F9", action: { SaveReplay: { seconds: 60 } } },
      { keys: "Ctrl+Shift+F10", action: { SaveReplay: { seconds: 120 } } },
    ],
    save_sound: true,
  };
  const hour = 3_600_000;
  let beforeImport: Config | null = null;
  let clips: Clip[] = ["Deadlock", "Deadlock", "Rocket League", "Desktop"].map((game, index) => ({
    path: `${config.clip_root}\\${game}\\clip-${index}.mp4`,
    name: `${game} clip ${index + 1}`,
    game,
    bytes: (40 + index * 23) * 1024 ** 2,
    modifiedMs: Date.now() - (index + 1) * 5 * hour,
    favorite: index === 0,
    trashed: false,
  }));
  const change = (path: string, edit: Partial<Clip>) => {
    clips = clips.map((clip) => (clip.path === path ? { ...clip, ...edit } : clip));
  };
  return {
    status: async () => ({
      replaySeconds: config.defaults.replay_seconds,
      hotkeys: config.hotkeys,
      status: {
        phase,
        paused: phase === "Paused",
        buffered_seconds: 90,
        capture_mode: "AutoGame",
        active_profile: null,
        storage: { free_bytes: 212 * 1024 ** 3, reserve_bytes: config.defaults.reserve_bytes },
        audio_routes: ["System", "Microphone"],
        revision: 0,
        detail: null,
        unavailable_hotkeys: [],
        recording_seconds: recordingSince === null ? null : Math.floor((Date.now() - recordingSince) / 1000),
      },
    }),
    startRecorder: async () => {},
    saveReplay: async () => {},
    setPaused: async (paused) => {
      phase = paused ? "Paused" : "Buffering";
    },
    startRecording: async () => {
      recordingSince = Date.now();
    },
    stopRecording: async () => {
      recordingSince = null;
    },
    settings: async () => structuredClone(config),
    saveSettings: async (next) => {
      config = structuredClone(next);
    },
    displays: async () => [{ id: "display:\\\\.\\DISPLAY1", width: 2560, height: 1440, primary: true }],
    audioDevices: async () => [
      { id: "demo-mic", name: "Demo microphone", input: true, default: true },
      { id: "demo-speakers", name: "Demo speakers", input: false, default: true },
    ],
    clipMarkers: async (path) => (path.endsWith("clip-0.mp4") ? [12, 47] : []),
    recommendedQuality: async () => "High",
    clips: async () => clips,
    setFavorite: async (path, favorite) => change(path, { favorite }),
    trash: async (path) => change(path, { trashed: true }),
    restore: async (path) => change(path, { trashed: false }),
    reveal: async () => {},
    trim: async (path) => path,
    thumbnail: async (path) => path,
    copy: async () => {},
    v2State: async () => ({
      found: {
        config: { ...structuredClone(config), defaults: { ...config.defaults, frames_per_second: 30 } },
        notes: ["Hotkeys stay Ctrl+Shift+F8, F9 and F10."],
      },
      canUndo: beforeImport !== null,
    }),
    v2Import: async () => {
      beforeImport = config;
      config = { ...config, defaults: { ...config.defaults, frames_per_second: 30 } };
    },
    v2Undo: async () => {
      config = beforeImport ?? config;
      beforeImport = null;
    },
    mediaUrl: () => "",
  };
}
