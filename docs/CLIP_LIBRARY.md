# Clip Library Domain

The first clip-library layer is deliberately independent of SQLite, JSON, media decoding, and the
filesystem. It defines the data and decisions those adapters will consume later.

## Identity and metadata

Every clip has a canonical, non-nil UUID independent of its filename or catalog row. Moving a file
therefore does not change clip identity. A record contains:

- title, absolute media path, known file size, and source duration;
- game ID and display name;
- captured, saved, and last-modified timestamps;
- favorite and canonical tags;
- available, missing, or corrupt media health;
- absent, queued, ready, or failed thumbnail state;
- isolated audio tracks with stable per-clip IDs, stream indices, roles, names, channels, and rates.

Validation is explicit and returns all field issues in deterministic order. It checks bounded text,
absolute paths, timestamp ordering, duration and size, unique audio IDs/stream indices, audio format
ranges, canonical tags, thumbnail invariants, and every edit reference.

## Non-destructive edits

Edits never change source duration or media metadata. An edit revision stores trim-in and trim-out
points plus optional decisions for each audio track:

- mute;
- solo;
- gain from -96 dB through +24 dB.

Trim points satisfy `0 <= in < out <= source duration`. Any changed edit requires a nonzero revision.
If at least one track is soloed, nonsolo tracks are effectively inaudible; mute still wins for a
soloed track. Rendering these decisions into new media is a later encoder concern.

## Search, filters, and sorting

The pure query function returns clip IDs by value from a caller-owned snapshot. Search terms are
case-insensitive, whitespace-normalized, ANDed, and matched across title, game, tags, and filename.
Filters cover tags, game ID, favorite state, media health, and a half-open capture-time range.

Sorting supports captured/saved/modified time, title, game, source duration, and file size. A primary
tie always falls back to ascending Clip ID, even for descending sorts, so pagination and refreshes do
not flicker when input order changes.

## Reconciliation plans

`plan_reconciliation` compares catalog snapshots with already-observed file metadata. It performs no
I/O and returns sorted actions for a future persistence adapter:

- mark an unobserved catalog file missing;
- mark a returned file available;
- relocate a stable ID found at a new path;
- refresh a changed file size;
- import an uncataloged orphan;
- request review instead of guessing for duplicate IDs or ambiguous paths.

Windows path matching is lexical, separator-normalized, and ASCII case-insensitive. Stable embedded
IDs from sidecars are preferred, but an existing exact path is kept when a second file claims the
same ID. Input ordering does not change the resulting plan.

The planner does not resolve links, decode files, delete anything, mint IDs, or mutate catalog data.
The adapter executing a plan must recheck filesystem state before committing it.

## Diagnostic

`naddle-library-doctor` builds an in-memory catalog, validates records, applies trim/audio decisions,
runs a filtered query, and prints a deterministic missing/moved/orphan reconciliation plan. It reads
and writes no user media.
