import type { ReactNode } from "react";
import type { Run } from "../../App";
import { api } from "../../lib/host";

/** After a new clip is saved: open it in the Library, or move the original to the trash and open the new one. */
export function AfterSave({ original, saved, run, onShow, unsaved, children }: {
  /** The clip that was edited. */
  original: string;
  /** The new clip. */
  saved: string;
  run: Run;
  /** Opens a clip in the Library. */
  onShow: (path: string) => void;
  /** The editor has changes that are not saved yet, so it still needs the original. */
  unsaved: boolean;
  /** More buttons after these two. */
  children?: ReactNode;
}) {
  const trashOriginal = async () => {
    if (await run(() => api.trash(original), "Moved the original to the trash. You can restore it.")) onShow(saved);
  };
  return (
    <div className="done" role="status">
      <p>Saved a new clip. Your original is untouched.</p>
      <div className="actions">
        <button onClick={() => onShow(saved)}>Show clip</button>
        <button disabled={unsaved} onClick={() => void trashOriginal()}>Move the original to trash</button>
        {children}
      </div>
    </div>
  );
}
