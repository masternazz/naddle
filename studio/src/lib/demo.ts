// Sample data for running the page in an ordinary browser. Never used in the desktop app.
import type { ChannelStatus, Clip, ClipDetails, Config, Phase } from "./contracts";
import type { Api } from "./host";

const demoDetails: ClipDetails = {
  seconds: 94.3,
  keyframes: Array.from({ length: 48 }, (_, i) => i * 2),
  has_mix: true,
  tracks: [
    { name: "Game", in_mix: true, volume_percent: 100 },
    { name: "Voice chat", in_mix: true, volume_percent: 120 },
    { name: "Microphone", in_mix: false, volume_percent: 100 },
  ],
};

// Believable shapes: steady game noise with explosions, talk in bursts, a mic that is mostly quiet.
function demoPeaks(track: number, seconds: number, clean: boolean): number[] {
  return Array.from({ length: Math.round(seconds * 20) }, (_, i) => {
    const t = i / 20;
    const jitter = Math.abs(Math.sin(i * 12.9898 + track * 78.233));
    if (track === 0) return Math.round(35 + 25 * Math.abs(Math.sin(t / 3)) + 30 * jitter * (Math.sin(t * 1.7) > 0.8 ? 1 : 0.3));
    const talking = Math.sin(t / (track === 1 ? 2.3 : 3.1) + track) > 0.35;
    return Math.round(talking ? 25 + 55 * jitter : clean ? 0 : 4 + 6 * jitter);
  });
}

export function demoApi(): Api {
  let cancelled = false;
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
      music_programs: ["Spotify.exe"],
      buffer: "Auto",
      channels: [],
      voice: { noise_suppression: false, gate: false, gate_open_db: -45, gain_db: 0 },
      show_cursor: true,
      rate_control: "Variable",
      keyframe_seconds: 2,
    },
    profiles: [],
    hotkeys: [
      { keys: "Ctrl+Shift+F8", action: { SaveReplay: { seconds: 30 } } },
      { keys: "Ctrl+Shift+F9", action: { SaveReplay: { seconds: 60 } } },
      { keys: "Ctrl+Shift+F10", action: { SaveReplay: { seconds: 120 } } },
      { keys: "Ctrl+Shift+F11", action: "ToggleRecording" },
    ],
    record_key_offered: true,
    save_sound: true,
    save_sound_volume: 70,
    own_save_sound: false,
    storage_limit_gb: null,
    overlay: { enabled: false, dot: true, messages: true, corner: "TopRight", panel_hotkey: null },
    updates: { test_versions: true },
    voice_clip: {
      enabled: false,
      phrases: [
        { phrase: "clip that", seconds: 30 },
        { phrase: "clip the last minute", seconds: 60 },
      ],
      auto_name: {
        enabled: true,
        max_chars: 48,
        stop_phrase: "stop",
        timeout_seconds: 8,
      },
    },
    edit_choices: { share: false, max_megabytes: 20, height: 1080 },
    welcome_pending: false,
    addons_note_pending: false,
  };
  let voiceInstalled = false;
  let autostart = false;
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
    lengthMs: [30_000, 61_000, 754_000, 94_300][index],
    editedFrom: null,
  }));
  clips.push({
    path: `${config.clip_root}\\Deadlock\\clip-0 edited.mp4`, name: "Deadlock best bit", game: "Deadlock",
    bytes: 12 * 1024 ** 2, modifiedMs: Date.now() - 4 * hour, favorite: false, trashed: false,
    lengthMs: 12_000, editedFrom: "clip-0.mp4",
  });
  const change = (path: string, edit: Partial<Clip>) => {
    clips = clips.map((clip) => (clip.path === path ? { ...clip, ...edit } : clip));
  };
  // Automatic is game, voice chat, music and microphone. Levels wobble so the bars can be seen moving.
  const channelStatus = (): ChannelStatus[] => {
    const music = config.defaults.music_programs.some((p) => p.trim() !== "") ? ["Music"] : [];
    const names = config.defaults.channels.length > 0
      ? config.defaults.channels.map(({ name, record }) => ({ name, record }))
      : ["Game", "Voice chat", ...music, "Microphone"].map((name) => ({ name, record: true }));
    return names.map(({ name, record }, index) => ({
      name,
      record,
      level_percent: record ? Math.round(55 + 30 * Math.sin(Date.now() / (400 + index * 170))) : 0,
    }));
  };
  return {
    channelLevels: async () => channelStatus(),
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
        channels: channelStatus(),
        revision: 0,
        detail: null,
        unavailable_hotkeys: [],
        recording_seconds: recordingSince === null ? null : Math.floor((Date.now() - recordingSince) / 1000),
        voice_clip_error: null,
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
    displays: async () => [{ id: "display:\\\\.\\DISPLAY1", name: "LG UltraGear", width: 2560, height: 1440, primary: true }],
    audioDevices: async () => [
      ...["Gaming", "Chat", "Media", "Aux", "Microphone"].map((kind, index) => ({
        id: `sonar-out-${index}`, name: `SteelSeries Sonar - ${kind} (SteelSeries Sonar Virtual Audio Device)`, input: false, default: false,
      })),
      { id: "sonar-in", name: "SteelSeries Sonar - Microphone (SteelSeries Sonar Virtual Audio Device)", input: true, default: false },
      { id: "focusrite-out", name: "Speakers (Focusrite USB Audio)", input: false, default: true },
      { id: "focusrite-in", name: "Analogue 1 + 2 (Focusrite USB Audio)", input: true, default: true },
      { id: "cable", name: "CABLE Input (VB-Audio Virtual Cable)", input: false, default: false },
    ],
    playingPrograms: async () => ["chrome.exe", "Discord.exe", "Spotify.exe", "vlc.exe"],
    runningPrograms: async () => ["game.exe", "chrome.exe", "Discord.exe"],
    pickFolder: async () => null,
    clipMarkers: async (path) => (path.endsWith("clip-0.mp4") ? [12, 47] : []),
    recommendedQuality: async () => "High",
    clips: async () => clips,
    startClip: async () => null,
    setFavorite: async (path, favorite) => change(path, { favorite }),
    trash: async (path) => change(path, { trashed: true }),
    restore: async (path) => change(path, { trashed: false }),
    emptyTrash: async () => { clips = clips.filter((clip) => !clip.trashed); },
    rename: async (path, name) => {
      const next = `${path.slice(0, path.lastIndexOf("\\") + 1)}${name}.mp4`;
      change(path, { path: next, name });
      return next;
    },
    reveal: async () => {},
    clipDetails: async () => demoDetails,
    trackPreview: async (_path, track, cleanVoice, mono) => {
      await new Promise((done) => setTimeout(done, 300 + track * 400));
      return { file: `demo-track-${track}${cleanVoice ? "-clean" : ""}${mono ? "-mono" : ""}.m4a`, peaks: demoPeaks(track, demoDetails.seconds, cleanVoice) };
    },
    exportEdit: async (path, _request, onProgress) => {
      cancelled = false;
      for (let step = 1; step <= 10; step++) {
        await new Promise((done) => setTimeout(done, 250));
        if (cancelled) throw new Error("Cancelled.");
        onProgress(step / 10);
      }
      return path.replace(".mp4", " edit.mp4");
    },
    cancelEdit: async () => {
      cancelled = true;
    },
    closeEditor: async () => {},
    saveEditChoices: async (choices) => {
      config = { ...config, edit_choices: { ...choices } };
    },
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
    measureNoise: async () => {
      await new Promise((done) => setTimeout(done, 3000));
      return -52;
    },
    getAutostart: async () => autostart,
    setAutostart: async (on) => {
      autostart = on;
    },
    playSaveSound: async () => {},
    chooseSaveSound: async (bytes) => {
      if (String.fromCharCode(...bytes.slice(0, 4)) !== "RIFF") throw new Error("This is not a WAV file.");
    },
    mediaUrl: () => "",
    version: async () => "0.5.0",
    checkUpdate: async () => null,
    installUpdate: async (_version, onProgress) => {
      for (let step = 1; step <= 10; step++) {
        await new Promise((done) => setTimeout(done, 200));
        onProgress(step / 10);
      }
    },
    addons: async () => ({ voice: { installed: voiceInstalled, version: voiceInstalled ? "0.5.0" : null, current: voiceInstalled } }),
    installAddon: async (_name, onProgress) => {
      onProgress(1);
      voiceInstalled = true;
    },
    removeAddon: async () => {
      voiceInstalled = false;
    },
  };
}
