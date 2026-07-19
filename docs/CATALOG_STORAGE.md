# Catalog Storage

The clip catalog now has a dependency-free persistent format and an in-memory mutation API. This is
an interim local store, not a database abstraction: SQLite can replace the adapter later without
changing the library model or query functions.

## In-memory catalog

`ClipCatalog` owns a mutex-protected, ID-sorted record snapshot and a monotonic 64-bit revision.
Upsert, remove, and persisted-snapshot restore validate before mutation. Inserts, content changes,
and successful removals increment the revision; identical upserts and missing removals do not.
Revision overflow, backward restores, duplicate IDs, invalid clips, and different content claiming
the current revision are rejected without changing state.

Removing a catalog record is only a metadata operation. The catalog API has no media deletion API.

## Binary format version 1

Catalog files use the `.nadc` format. Every integer is little-endian. The 32-byte header contains:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | Magic `NADC` |
| 4 | 2 | Format version (`1`) |
| 6 | 2 | Header size (`32`) |
| 8 | 8 | Catalog revision |
| 16 | 4 | Clip-record count |
| 20 | 8 | Payload byte count |
| 28 | 4 | Payload CRC32 |

Each clip is prefixed with a 32-bit record length, then contains every current library-model field:
UUID, media metadata, game and timestamps, isolated audio metadata, tags/favorite, thumbnail and
health state, trim points, and per-track mix edits.

Bounds are checked before allocation: 64 MiB per file, 100,000 clips, 1 MiB per clip record, 64 audio
tracks, 64 track edits, and field-specific text limits. Text and paths use strict UTF-8; overlong
sequences, surrogate code points, truncation, null bytes, trailing bytes, unknown enums, invalid
reserved fields, checksum mismatches, duplicate IDs, and domain-invalid records are rejected.
Records are encoded in ascending Clip ID order for deterministic output.

## Atomic commit and recovery

Saving follows these steps:

1. Validate the entire snapshot and encode it in memory.
2. Create a uniquely named temporary file beside the target catalog.
3. Write and flush the complete temporary file.
4. Atomically replace the target in the same directory with write-through semantics.

An encoding or validation failure occurs before step 2 and leaves the previous catalog untouched.
Temporary cleanup never targets clip media.

A missing catalog is initialized with a valid empty snapshot. A corrupt or oversized catalog is
renamed in the same directory to the first unused `.corrupt.N` path. Only after quarantine succeeds
is a new empty catalog committed. Quarantine never overwrites an earlier recovery artifact, making
the original bytes available for inspection or future repair.

The recorder remains the intended single writer. Atomic replacement protects readers from partial
files but does not provide cross-process transaction conflict resolution.

## Diagnostic

`naddle-catalog-doctor` uses a process-specific temporary directory to exercise missing-file
creation, catalog mutation, deterministic save/load, deliberate corruption, quarantine recovery,
and source-media preservation. It removes only its own temporary diagnostic directory afterward.
