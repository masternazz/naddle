import { useCallback, useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import { withSavedVolumes } from "../lib/channels";
import type { Config } from "../lib/contracts";

/** The saved settings as an editable draft. Nothing changes until `save`. */
export function useConfig(run: Run) {
  const [saved, setSaved] = useState<Config | null>(null);
  const [draft, setDraft] = useState<Config | null>(null);

  // Reading goes around `run` so that it never clears the message about what just happened.
  const reload = useCallback(() => {
    api.settings().then(
      (config) => {
        setSaved(config);
        setDraft(config);
      },
      (error) => run(() => Promise.reject(error)),
    );
  }, [run]);
  useEffect(reload, [reload]);

  return {
    saved,
    draft,
    setDraft,
    reload,
    changed: JSON.stringify(saved) !== JSON.stringify(draft),
    discard: () => setDraft(saved),
    save: async (): Promise<boolean> => {
      if (!draft) return false;
      let next = draft;
      const done = await run(async () => {
        const fresh = await api.settings();
        // Settings never edits the editor's Save as or the first-start flag, so the draft's copies may be stale.
        const presetKeys = ["output_height", "frames_per_second", "bitrate_bits_per_second"] as const;
        let defaults = draft.defaults;
        // The first start ran while Settings was open: keep its preset for every field the draft did not change.
        if (saved?.welcome_pending && !fresh.welcome_pending) {
          defaults = { ...defaults };
          for (const key of presetKeys) {
            if (draft.defaults[key] === saved.defaults[key]) (defaults as Record<(typeof presetKeys)[number], unknown>)[key] = fresh.defaults[key];
          }
        }
        // The Add-ons page writes these three directly, so take the fresh value of each the draft did not change.
        if (draft.defaults.voice.noise_suppression === saved?.defaults.voice.noise_suppression) {
          defaults = { ...defaults, voice: { ...defaults.voice, noise_suppression: fresh.defaults.voice.noise_suppression } };
        }
        const overlay = draft.overlay.enabled === saved?.overlay.enabled ? { ...draft.overlay, enabled: fresh.overlay.enabled } : draft.overlay;
        const voice_clip = draft.voice_clip.enabled === saved?.voice_clip.enabled ? { ...draft.voice_clip, enabled: fresh.voice_clip.enabled } : draft.voice_clip;
        next = {
          ...withSavedVolumes({ ...draft, defaults, overlay, voice_clip }, fresh),
          edit_choices: fresh.edit_choices,
          welcome_pending: fresh.welcome_pending,
          addons_note_pending: fresh.addons_note_pending,
        };
        await api.saveSettings(next);
      }, "Settings saved.");
      if (!done) return false;
      setSaved(next);
      // What was typed meanwhile stays.
      setDraft((now) => (now === draft ? next : now));
      return true;
    },
  };
}
