import { useId } from "react";

/**
 * A list of programs, one file name per line, with a button for each program Windows lists as playing sound now
 * and not in the list yet. A click adds that name; typing still works.
 */
export function ProgramPicker({ label, placeholder, rows, value, onChange, playing, onLook }: {
  label: string;
  placeholder: string;
  rows: number;
  value: string[];
  onChange: (next: string[]) => void;
  /** File names; null until Windows has been asked. */
  playing: string[] | null;
  onLook: () => void;
}) {
  const heading = useId();
  const listed = new Set(value.map((name) => name.trim().toLowerCase()));
  const offered = (playing ?? []).filter((name) => !listed.has(name.toLowerCase()));
  return (
    <>
      <label>
        {label}
        <textarea rows={rows} placeholder={placeholder} value={value.join("\n")}
          onChange={(e) => onChange(e.target.value.split("\n"))} />
      </label>
      <p className="note" id={heading}>Playing sound now</p>
      <div className="actions" role="group" aria-labelledby={heading}>
        {offered.map((name) => (
          <button key={name} type="button" onClick={() => onChange([...value.filter((line) => line.trim()), name])}>
            {name}
          </button>
        ))}
        <button type="button" onClick={onLook}>Look again</button>
      </div>
      {playing !== null && offered.length === 0 && <p className="note">Nothing else is playing sound.</p>}
    </>
  );
}
