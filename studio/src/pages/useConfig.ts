import { useCallback, useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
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
      if (draft && (await run(() => api.saveSettings(draft), "Settings saved."))) setSaved(draft);
    },
  };
}
