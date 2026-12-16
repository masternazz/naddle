import type { Config, Settings } from "./contracts";

/** The settings with what the recorder changes live blanked out, as `pipeline_settings` does in the host. */
function pipeline(settings: Settings) {
  return {
    ...settings,
    focus_privacy: null,
    reserve_bytes: null,
    excluded_executables: null,
    voice: null,
    show_cursor: null,
    channels: settings.channels.map((channel) => ({ ...channel, record: true, in_mix: true, volume_percent: 100, delay_ms: 0 })),
  };
}

/** A profile counts by its program and its recording settings; its name and overlay switch change nothing live. */
const games = (config: Config) =>
  config.profiles.map(({ matcher, overrides }) => ({ matcher, overrides: { ...overrides, hide_overlay: null } }));

const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

/**
 * Whether saving `draft` over `saved` makes the recorder restart its buffer. A game's settings count even when that
 * game is not being recorded, so the note may show once when it turns out not to be needed.
 */
export function needsRestart(saved: Config, draft: Config): boolean {
  return saved.clip_root !== draft.clip_root
    || !same(pipeline(saved.defaults), pipeline(draft.defaults))
    || !same(games(saved), games(draft));
}
