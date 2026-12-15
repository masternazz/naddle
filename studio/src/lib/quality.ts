import type { Settings } from "./contracts";

export type Preset = "Low" | "Medium" | "High" | "Native";
export const PRESET_NAMES: Preset[] = ["Low", "Medium", "High", "Native"];
export const PRESETS: Record<Preset, Pick<Settings, "output_height" | "frames_per_second" | "bitrate_bits_per_second">> = {
  Low: { output_height: 720, frames_per_second: 30, bitrate_bits_per_second: 5_000_000 },
  Medium: { output_height: 1080, frames_per_second: 60, bitrate_bits_per_second: 12_000_000 },
  High: { output_height: 1440, frames_per_second: 60, bitrate_bits_per_second: 20_000_000 },
  Native: { output_height: null, frames_per_second: 60, bitrate_bits_per_second: 30_000_000 },
};

/** The preset whose values these are, or "Custom". */
export function presetOf(settings: Settings): Preset | "Custom" {
  return PRESET_NAMES.find((name) => {
    const preset = PRESETS[name];
    return preset.output_height === settings.output_height
      && preset.frames_per_second === settings.frames_per_second
      && preset.bitrate_bits_per_second === settings.bitrate_bits_per_second;
  }) ?? "Custom";
}
