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
    draft,
    setDraft,
    reload,
    changed: JSON.stringify(saved) !== JSON.stringify(draft),
    discard: () => setDraft(saved),
    save: async () => {
      if (!draft) return;
      let next = draft;
      const done = await run(async () => {
        const fresh = await api.settings();
        // Settings never edits the editor's Save as, so the draft's copy may be stale.
        next = { ...withSavedVolumes(draft, fresh), edit_choices: fresh.edit_choices };
        await api.saveSettings(next);
      }, "Settings saved.");
      if (!done) return;
      setSaved(next);
      // What was typed meanwhile stays.
      setDraft((now) => (now === draft ? next : now));
    },
  };
}
