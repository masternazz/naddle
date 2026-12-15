import type { Tab } from "./Settings";
import { api } from "../lib/host";
import { PRESETS, type Preset } from "../lib/quality";

export interface WelcomeFacts { keys: string | null; seconds: number; folder: string; preset: Preset }

/**
 * On a fresh install only: sets the quality recommended for this PC (so Quality no longer shows "Custom") and marks
 * the first start done, then returns what the card shows. Null on every later start.
 */
export async function firstStart(): Promise<WelcomeFacts | null> {
  const config = await api.settings();
  if (!config.welcome_pending) return null;
  const preset = await api.recommendedQuality().catch((): Preset => "Medium");
  // Read again: the recorder may have written to the file while the recommendation was worked out.
  const fresh = await api.settings();
  if (!fresh.welcome_pending) return null;
  await api.saveSettings({ ...fresh, defaults: { ...fresh.defaults, ...PRESETS[preset] }, welcome_pending: false });
  const save = fresh.hotkeys.find(({ action }) => typeof action === "object" && "SaveReplay" in action);
  const seconds = save && typeof save.action === "object" && "SaveReplay" in save.action ? save.action.SaveReplay.seconds : fresh.defaults.replay_seconds;
  return { keys: save?.keys ?? null, seconds, folder: fresh.clip_root, preset };
}

export function Welcome({ facts, recording, onChange, onDone }: {
  facts: WelcomeFacts; recording: boolean; onChange: (tab: Tab) => void; onDone: () => void;
}) {
  return (
    <section className="welcome" aria-label="Welcome">
      {recording && <p>Naddle is recording.</p>}
      <p>
        {facts.keys ? `${facts.keys} saves the last ${facts.seconds} s.` : "No key saves a replay yet."}{" "}
        <button type="button" aria-label="Change the save key" onClick={() => onChange("Keys & overlay")}>Change</button>
      </p>
      <p>Clips go to {facts.folder}. <button type="button" aria-label="Change the clip folder" onClick={() => onChange("Basics")}>Change</button></p>
      <p>Quality: {facts.preset}, picked for this PC. <button type="button" aria-label="Change the quality" onClick={() => onChange("Basics")}>Change</button></p>
      <div className="actions"><button type="button" className="primary" onClick={onDone}>Done</button></div>
    </section>
  );
}
