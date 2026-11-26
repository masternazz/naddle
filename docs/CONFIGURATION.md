# Configuration persistence and game profiles

Naddle stores settings in a deterministic, versioned UTF-8 format beginning with
`NADDLE-CONFIG<TAB>2`. The format is intentionally small and strict; it does not require a JSON
library or accept JSON's more ambiguous edge cases.

Every `AppSettings` field is present in every document. Unknown, missing, duplicate, malformed, and
out-of-range fields are rejected. Strings are quoted and support backslash, quote, newline, return,
tab, and byte escapes. The complete document is validated before it can be returned for application
or written to disk. Unsupported format and `AppSettings` schema versions require an explicit future
migration rather than guessing.

Version 2 also persists the validated global replay-hotkey list. Version 1 documents are migrated
in memory by adding the safe default 30, 60, and 120 second bindings; the next save writes version
2. Future-version documents remain rejected rather than guessed.

## Atomic storage

Saving follows this sequence on Windows:

1. Validate and encode the complete document in memory.
2. Create a uniquely named temporary file in the destination directory.
3. Write the complete UTF-8 payload and call `FlushFileBuffers`.
4. Replace an existing destination with `ReplaceFileW`, or install the first file with
   write-through `MoveFileExW`.
5. Delete the private temporary file if any step fails.

The same-directory temporary file keeps replacement on one volume. Invalid settings never replace
the last known-good file.

Loading a missing file returns validated defaults. A syntactically corrupt or semantically invalid
file is moved to `settings.naddle.corrupt`, with a numeric suffix when needed, and defaults are
returned. The preserved file and codec error can be shown to the user or attached to a bug report.
Ordinary read failures are reported as errors rather than being mistaken for a missing file.

## Per-game profiles

A profile contains a name, one executable matcher, and a complete validated `AppSettings` snapshot.
Matchers are either:

- `exact_path`: an absolute executable path such as `C:\Games\Example\game.exe`;
- `filename`: a filename such as `game.exe`, allowing the profile to follow installations.

Windows matching is ordinal and case-insensitive. Paths are normalized lexically without touching
the filesystem. Exact full-path matches are always evaluated before filename matches, regardless of
profile order. Duplicate exact paths and duplicate filenames are rejected case-insensitively because
they would make the selected settings ambiguous. A full-path profile and a filename profile may both
exist; the documented precedence makes that result deterministic.

Studio's **Settings → Profiles...** opens the on-demand profile editor. The list contains persisted
profiles. Select a profile to edit its display name, match kind, or executable. **Add** starts a new
draft with a complete snapshot of the currently saved global settings; enter a name and matcher,
then **Save** to persist it. **Remove** deletes only the selected profile, never clips.

Snapshots are independent of later global changes. To replace a profile's snapshot, save the desired
global settings in Settings, select the profile, click **Copy saved global settings**, then **Save**.
Unsaved Settings edits are not copied. The editor shows the snapshot's capture mode, focus-loss
privacy mode, storage budget, and main audio-track choices. All remaining `AppSettings` fields are
copied and preserved too.

Before saving, Studio validates the complete profile list with `validate_profiles` and shows the
local validation error for invalid or ambiguous matchers. Invalid edits leave the saved document
intact. Profile writes load the latest document and update only profiles, preserving global settings
and hotkeys. `ConfigurationStore` performs the atomic save, then Studio asks the Recorder Host to
reload through the existing settings IPC. If the Host is stopped, the profiles apply on its next
start; a reload failure is reported separately from a successful save. Studio never owns capture.

## Diagnostic

`naddle-config-doctor` uses a unique temporary directory to verify missing-file defaults, atomic
save/load, exact-path profile precedence, and corrupt-file quarantine. It removes the temporary
directory after a successful run and never touches the user's real configuration.
