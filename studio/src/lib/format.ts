import type { Phase } from "./contracts";

export function clock(seconds: number): string {
  const whole = Math.max(0, Math.round(seconds));
  return `${Math.floor(whole / 60)}:${String(whole % 60).padStart(2, "0")}`;
}

export function size(bytes: number): string {
  return bytes >= 1024 ** 3
    ? `${(bytes / 1024 ** 3).toFixed(1)} GB`
    : `${Math.max(1, Math.round(bytes / 1024 ** 2))} MB`;
}

const DAY_NAMES = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];
const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

/** "21:14", local time. */
export function hourMinute(ms: number): string {
  const d = new Date(ms);
  return `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`;
}

/** "8 Dec", with the year when it is not this year. */
function date(d: Date, now: number): string {
  const year = d.getFullYear() === new Date(now).getFullYear() ? "" : ` ${d.getFullYear()}`;
  return `${d.getDate()} ${MONTHS[d.getMonth()]}${year}`;
}

/** When a clip was saved: "Today 21:14", "Yesterday 21:14", "Mon 21:14" within a week, then "1 Dec 21:14". */
export function when(ms: number, now = Date.now()): string {
  const d = new Date(ms);
  // Rounded: a day with a clock change has 23 or 25 hours.
  const days = Math.round((new Date(now).setHours(0, 0, 0, 0) - new Date(ms).setHours(0, 0, 0, 0)) / 86_400_000);
  const day = days === 0 ? "Today"
    : days === 1 ? "Yesterday"
      : days > 1 && days < 7 ? DAY_NAMES[d.getDay()].slice(0, 3)
        : date(d, now);
  return `${day} ${hourMinute(ms)}`;
}

/** A play session's day: "Tuesday 8 Dec". */
export function longDay(ms: number, now = Date.now()): string {
  const d = new Date(ms);
  return `${DAY_NAMES[d.getDay()]} ${date(d, now)}`;
}

/** What each state means and what the user can do about it. */
export const PHASES: Record<Phase | "Offline", { title: string; help: string; tone: "ready" | "hold" | "fault" }> = {
  Offline: { title: "Recorder is not running", help: "Start it to keep a replay buffer.", tone: "fault" },
  Idle: { title: "Recorder is idle", help: "Nothing is being captured.", tone: "hold" },
  WaitingForGame: {
    title: "Waiting for a game",
    help: "Open a game, or add a profile for one that is not found by itself.",
    tone: "hold",
  },
  Buffering: { title: "Replay is ready", help: "The last moments are being kept.", tone: "ready" },
  Paused: { title: "Paused", help: "Nothing new is captured. What is buffered can still be saved.", tone: "hold" },
  Saving: { title: "Saving", help: "Writing the clip.", tone: "ready" },
  PrivacyMasking: {
    title: "Privacy is on",
    help: "The game is not in front, so other apps are kept out of the replay.",
    tone: "hold",
  },
  StoragePaused: {
    title: "Paused for disk space",
    help: "Free some space. No clips are deleted for you.",
    tone: "fault",
  },
  Faulted: { title: "Recorder needs attention", help: "Resume to try again.", tone: "fault" },
};

/** After a game closes the recorder waits for the next one but still holds its replay. */
export const canSave = (phase: Phase, buffered = 0) =>
  ["Buffering", "Paused", "Saving", "PrivacyMasking"].includes(phase) || (phase === "WaitingForGame" && buffered > 0);
