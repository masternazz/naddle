import type { VoiceClipPhrase, VoiceClipSettings } from "../../lib/contracts";

function normalizePhrase(text: string): string {
  return text
    .toLowerCase()
    .replace(/[^a-z0-9\p{L}\p{N}]+/gu, " ")
    .trim()
    .replace(/\s+/g, " ");
}

/** Returns true when voice-clip settings contain invalid or duplicate values that cannot be saved. */
export function voiceClipInvalid(voiceClip: VoiceClipSettings): boolean {
  if (
    voiceClip.auto_name.max_chars < 8 ||
    voiceClip.auto_name.max_chars > 120 ||
    voiceClip.auto_name.timeout_seconds < 2 ||
    voiceClip.auto_name.timeout_seconds > 30 ||
    normalizePhrase(voiceClip.auto_name.stop_phrase) === "" ||
    (voiceClip.enabled && voiceClip.phrases.length === 0)
  ) {
    return true;
  }
  const seen = new Set<string>();
  for (const item of voiceClip.phrases) {
    const norm = normalizePhrase(item.phrase);
    if (norm === "" || item.seconds < 5 || item.seconds > 1200 || seen.has(norm)) {
      return true;
    }
    seen.add(norm);
  }
  return false;
}

function PhraseRow({
  entry,
  duplicate,
  onChange,
  onRemove,
}: {
  entry: VoiceClipPhrase;
  duplicate: boolean;
  onChange: (next: VoiceClipPhrase) => void;
  onRemove: () => void;
}) {
  const empty = normalizePhrase(entry.phrase) === "";
  return (
    <div className="voice-row">
      <div>
        <input
          aria-label="Voice phrase"
          placeholder="e.g. clip that"
          maxLength={100}
          required
          value={entry.phrase}
          onChange={(e) => onChange({ ...entry, phrase: e.target.value })}
        />
        {empty && <span className="taken">Enter a phrase</span>}
        {!empty && duplicate && <span className="taken">Duplicate phrase</span>}
      </div>
      <input
        aria-label="Clip seconds"
        type="number"
        min={5}
        max={1200}
        required
        value={entry.seconds}
        onChange={(e) => onChange({ ...entry, seconds: Number(e.target.value) })}
      />
      <span className="note">seconds</span>
      <button type="button" onClick={onRemove}>Remove</button>
    </div>
  );
}

export function VoiceClipSection({
  voiceClip,
  error,
  onChange,
}: {
  voiceClip: VoiceClipSettings;
  error: string | null;
  onChange: (next: VoiceClipSettings) => void;
}) {
  const set = (edit: Partial<VoiceClipSettings>) => onChange({ ...voiceClip, ...edit });
  const setAutoName = (edit: Partial<VoiceClipSettings["auto_name"]>) =>
    onChange({ ...voiceClip, auto_name: { ...voiceClip.auto_name, ...edit } });

  const counts = new Map<string, number>();
  for (const item of voiceClip.phrases) {
    const norm = normalizePhrase(item.phrase);
    if (norm) counts.set(norm, (counts.get(norm) ?? 0) + 1);
  }

  return (
    <fieldset>
      <legend>Voice clipping</legend>
      <label className="check">
        <input
          type="checkbox"
          checked={voiceClip.enabled}
          onChange={(e) => set({ enabled: e.target.checked })}
        />
        Listen for voice clip phrases
      </label>
      <p className="note">
        Experimental, and not yet tried with every microphone. Off until you turn it on. While it is on, Naddle
        listens to your microphone for these phrases. Windows recognizes them on this PC. No audio is kept or sent.
      </p>
      {voiceClip.enabled && error && <p className="taken" role="alert">{error}</p>}
      {voiceClip.enabled && voiceClip.phrases.length === 0 && (
        <p className="taken">Add at least one phrase to use voice clipping.</p>
      )}

      {voiceClip.enabled && (
        <>
          {voiceClip.phrases.map((entry, index) => {
            const norm = normalizePhrase(entry.phrase);
            const duplicate = norm !== "" && (counts.get(norm) ?? 0) > 1;
            return (
              <PhraseRow
                key={index}
                entry={entry}
                duplicate={duplicate}
                onChange={(next) =>
                  set({
                    phrases: voiceClip.phrases.map((item, at) => (at === index ? next : item)),
                  })
                }
                onRemove={() =>
                  set({
                    phrases: voiceClip.phrases.filter((_, at) => at !== index),
                  })
                }
              />
            );
          })}
          <button
            type="button"
            onClick={() => set({ phrases: [...voiceClip.phrases, { phrase: "", seconds: 30 }] })}
          >
            Add phrase
          </button>
          <p className="note">Each phrase saves the last 5 to 1200 seconds.</p>

          <label className="check">
            <input
              type="checkbox"
              checked={voiceClip.auto_name.enabled}
              onChange={(e) => setAutoName({ enabled: e.target.checked })}
            />
            Name clips with your voice after clipping
          </label>
          {voiceClip.auto_name.enabled && (
            <>
              <label>
                Stop phrase
                <input
                  maxLength={40}
                  placeholder="stop"
                  required
                  value={voiceClip.auto_name.stop_phrase}
                  onChange={(e) => setAutoName({ stop_phrase: e.target.value })}
                />
              </label>
              {normalizePhrase(voiceClip.auto_name.stop_phrase) === "" && (
                <span className="taken">Enter a stop phrase</span>
              )}
              <p className="note">Say this word or phrase to stop naming early.</p>
              <label>
                Character limit
                <input
                  type="number"
                  min={8}
                  max={120}
                  required
                  value={voiceClip.auto_name.max_chars}
                  onChange={(e) => setAutoName({ max_chars: Number(e.target.value) })}
                />
              </label>
              <label>
                Listen timeout (seconds)
                <input
                  type="number"
                  min={2}
                  max={30}
                  required
                  value={voiceClip.auto_name.timeout_seconds}
                  onChange={(e) => setAutoName({ timeout_seconds: Number(e.target.value) })}
                />
              </label>
            </>
          )}
        </>
      )}
    </fieldset>
  );
}
