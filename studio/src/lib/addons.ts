import { api } from "./host";

/** What an add-on costs when on. Measured on the VM by scripts/vm/addons-test.ps1; null until then. */
export interface Cost { memory: string; cpu: string; on: string }
export const COSTS: Record<"overlay" | "cleanup" | "voice", Cost | null> = { overlay: null, cleanup: null, voice: null };
/** The download size of naddle-voice.exe, written from the built file at release time; null until then. */
export const VOICE_SIZE: string | null = null;
export function costLine(cost: Cost | null): string {
  return cost ? `Cost when on: ${cost.memory} memory and ${cost.cpu} CPU, measured on ${cost.on}.` : "Cost when on: not measured yet.";
}

/** Whether the one-time note about Voice clipping moving to an add-on should show. Clears the flag when it never applies. */
export async function addonsNote(): Promise<boolean> {
  const config = await api.settings();
  if (!config.addons_note_pending) return false;
  const voice = (await api.addons()).voice;
  if (config.voice_clip.enabled && !(voice.installed && voice.current)) return true;
  await clearAddonsNote();
  return false;
}

/** Saves the flag as false on a fresh read, so nothing else is overwritten. */
export async function clearAddonsNote(): Promise<void> {
  const fresh = await api.settings();
  await api.saveSettings({ ...fresh, addons_note_pending: false });
}
