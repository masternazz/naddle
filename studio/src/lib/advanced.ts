// Pure logic for the Advanced tab: which microphone is measured, the storage warning, the autostart switch.
import type { Settings } from "./contracts";
import { size } from "./format";

const GB = 1024 ** 3;

/** The microphone to measure: `none` when there is no microphone channel; a null id is the Windows default. */
export type MicChoice = { kind: "none" } | { kind: "device"; id: string | null };

export function micChoice(settings: Settings): MicChoice {
  if (settings.channels.length === 0) {
    return settings.microphone ? { kind: "device", id: settings.microphone_device } : { kind: "none" };
  }
  const mic = settings.channels.find((c) => c.voice && c.record && typeof c.source === "object" && "Input" in c.source);
  return mic && typeof mic.source === "object" && "Input" in mic.source
    ? { kind: "device", id: mic.source.Input }
    : { kind: "none" };
}

/** True for virtual mixers and cleaners that often clean the microphone already. */
export const probablyCleaned = (deviceName: string | undefined) => /sonar|broadcast|voicemeeter/i.test(deviceName ?? "");

/** A plain warning when the clips already use more than the limit; null when fine or no limit. */
export function overLimit(usedBytes: number, limitGb: number | null): string | null {
  if (limitGb === null || usedBytes <= limitGb * GB) return null;
  return `Your clips use ${size(usedBytes)}, which is already over ${limitGb} GB. After the next save, the oldest ones that are not favorites go to the Recycle Bin until it fits.`;
}

/** Applies the switch at once; if Windows refuses, the switch goes back and the reason is shown. */
export async function changeAutostart(
  set: (on: boolean) => Promise<void>,
  on: boolean,
): Promise<{ on: boolean; error: string | null }> {
  try {
    await set(on);
    return { on, error: null };
  } catch (error) {
    return { on: !on, error: `Could not change this: ${String(error)}` };
  }
}

export const START_LIMIT_GB = 50;
