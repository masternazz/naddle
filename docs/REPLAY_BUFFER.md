# Replay buffer core

`naddle::replay::ReplayBuffer` owns the metadata and retention decisions for Naddle's rolling
segment buffer. It deliberately performs no filesystem I/O and has no media-container dependency.
The capture/muxing layer writes segment files; this component decides which finalized files form a
clip and which files may be deleted.

## State model

```text
begin_segment
     |
     v
  Writing -- finalize_writing --> Ready -- cleanup --> PendingDeletion
     |                                |                       |
     +------ cancel_writing ----------+                       |
                                                              v
                                                acknowledge_deleted
                                                   (record removed)
```

- Exactly zero or one segment is `Writing`.
- `Ready` means the muxer has finalized the file and it may be pinned by a clip snapshot.
- `PendingDeletion` means no snapshot referenced the segment when it was scheduled. The caller may
  delete its path. It remains in the manifest and is returned on later cleanup calls until deletion
  is acknowledged.
- `acknowledge_deleted` removes metadata only after the filesystem layer reports successful
  deletion. If deletion fails, do not acknowledge it; the next cleanup call returns it again.

There is intentionally no direct `Ready -> removed` transition. The two-step deletion protocol
keeps cleanup retryable and prevents a crash between a retention decision and filesystem deletion
from silently losing track of a file.

## Time and overlap invariants

Times are `std::chrono::nanoseconds` values from one monotonic clock domain. Wall-clock timestamps
must not be used. Media ranges are half-open, `[start, end)`, so adjacent segments such as `[0, 10)`
and `[10, 20)` do not overlap.

The buffer enforces:

- Segment start times never decrease.
- Finalized segment end times never decrease.
- Ready segments have positive duration.
- A writer's observed end and byte size never decrease.
- Segment paths and IDs are unique among live records.

Overlapping finalized ranges are valid. For example, `[0, 10)` followed by `[8, 20)` supports muxer
preroll. A snapshot includes every `Ready` segment whose range overlaps the request. It does not
trim packets to the requested boundaries; mux/export code handles exact clip boundaries and keyframe
alignment later.

## Snapshot safety

`take_snapshot` copies reference-counted pins while holding the buffer lock. `ClipSnapshot` is
copyable, and every copy keeps the selected segments pinned. Cleanup may schedule a `Ready` segment
only when the ring holds its sole reference. Therefore:

- Current `Writing` segments are never returned by snapshots or cleanup.
- `PendingDeletion` segments are never returned by a new snapshot.
- A segment referenced by any live snapshot is never transitioned to `PendingDeletion`.
- Snapshot metadata stays immutable for the lifetime of the snapshot.

Destroy every snapshot copy after the clip writer has opened or copied all required input. Holding a
snapshot indefinitely intentionally allows the replay buffer to exceed its retention limits.

## Retention decisions

`cleanup(now, free_disk_bytes)` evaluates three independent constraints:

1. `maximum_age`: schedules every expired, unpinned Ready segment.
2. `maximum_bytes`: schedules oldest remaining unpinned segments until projected retained bytes are
   at or below the limit.
3. `low_disk_reserve_bytes`: schedules oldest remaining unpinned segments until current free bytes
   plus scheduled deletion bytes reach the reserve.

Missing age/byte limits are disabled. A zero value means immediate retirement or a zero-byte target.
The low-disk reserve is always active, with zero disabling it in practice.

`CleanupResult` separates observed and projected values:

- `retained_bytes` includes Ready, PendingDeletion, and Writing bytes currently known to metadata.
- `scheduled_bytes` includes all PendingDeletion records, including retries from earlier calls.
- `projected_retained_bytes` assumes every returned candidate is deleted successfully.
- `projected_free_disk_bytes` is the supplied free space plus scheduled bytes, using saturating
  arithmetic.
- The three `*_satisfied` flags report whether the projection meets each policy.

A false flag is expected when snapshots pin too much data, the current writer alone exceeds a
limit, or there is insufficient deletable data. Cleanup does not abort recording and never violates
the pin/writer safety rules to satisfy a limit. The coordinator can respond by warning the user,
reducing capture quality, stopping the writer safely, or retrying after snapshots complete.

The supplied `free_disk_bytes` should represent the filesystem containing the segment directory.
The implementation does not query disk state, and scheduled byte size is only an estimate of space
that deletion will recover.

## Crash-recovery manifest

`manifest()` returns a versioned persistence model containing ordered segment metadata, the next ID,
and monotonic timeline watermarks. A storage layer should atomically persist it (write a temporary
file, flush it, and replace the prior manifest) after every state transition that must survive a
crash.

On startup:

1. Construct a pristine `ReplayBuffer` with the desired current retention policy.
2. Decode the persisted representation into `ReplayManifest`.
3. Call `restore_manifest`.
4. Run cleanup and delete any returned partial/pending files.
5. Reconcile the segment directory separately: files absent from the manifest are orphans and should
   be quarantined or deleted only after validating that no active process owns them.

Restore validates format version, IDs, paths, ranges, ordering, and watermarks before taking the
buffer lock. It is atomic: a rejected manifest changes nothing. A `Writing` entry belongs to the
crashed process and is converted to `PendingDeletion`; partial media is never promoted to `Ready`.
Restore accepts at most one Writing entry and only as the final ordered entry.

Monotonic clock values generally do not survive a machine reboot as a meaningful age reference. The
storage coordinator should detect a boot/session change and treat restored Ready files according to
an explicit startup policy (for example, schedule all old session segments) rather than comparing
them to the new boot's clock. The metadata model intentionally leaves that product decision outside
the ring.

## Threading and failure behavior

All public `ReplayBuffer` operations are serialized by an internal mutex. `ClipSnapshot` reads do not
take that mutex because pinned Ready metadata is immutable. Different threads may update capture
metadata, request clips, inspect stats/manifests, and run retention concurrently. Moving or destroying
the `ReplayBuffer` itself still requires external lifetime synchronization.

Normal validation failures return `ReplayError`; they do not partially mutate state. The constructor
throws `std::invalid_argument` only for a negative maximum age. Memory-allocation and filesystem-path
allocation failures retain normal C++ exception behavior. No method catches or hides those process-
level resource failures.

The implementation does not:

- create, rename, flush, validate, or delete media files;
- discover actual free disk space;
- split segments on keyframes;
- serialize the manifest;
- guarantee that byte metadata equals allocated-on-disk size.

Those operations belong to the segment writer and storage coordinator. Keeping them outside the ring
makes the deletion safety contract testable without touching disk.

## Build integration

Add `engine/src/replay_buffer.cpp` to `naddle_engine`, then add a dedicated test executable from
`tests/replay_buffer_tests.cpp` linked to `Naddle::Engine` and register it with CTest. The replay code
uses only the C++20 standard library.
