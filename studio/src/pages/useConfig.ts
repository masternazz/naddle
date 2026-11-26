import { useEffect, useState } from "react";
import type { Run } from "../App";
import { api } from "../lib/host";
import type { Config } from "../lib/contracts";

/** The saved settings as an editable draft. Nothing changes until `save`. */
export function useConfig(run: Run) {
  const [saved, setSaved] = useState<Config | null>(null);
  const [draft, setDraft] = useState<Config | null>(null);

  useEffect(() => {
    run(async () => {
      const config = await api.settings();
      setSaved(config);
      setDraft(config);
    });
  }, [run]);

  return {
    draft,
    setDraft,
    changed: JSON.stringify(saved) !== JSON.stringify(draft),
    discard: () => setDraft(saved),
    save: async () => {
      if (draft && (await run(() => api.saveSettings(draft), "Settings saved."))) setSaved(draft);
    },
  };
}
