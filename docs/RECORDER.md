# Recorder coordinator

`naddle::recorder::RecorderCoordinator` is the deterministic control plane for the per-user recorder
process. It owns recorder state, settings revision handoff, clip-finalization admission, and recovery
policy. It does not capture frames, open devices, encode media, touch the replay filesystem, create
threads, sleep, or perform IPC.

## State model

```text
Stopped -- start --> Starting -- pipeline_started --> Buffering
                              |                         |
                              |                    request_save
                              |                         v
                              |                       Saving
                              |                         |
                              |             last finalization completed
                              |                         v
                              +-------------------- Buffering

Starting / Buffering / Saving -- stop or restart --> Stopping -- pipeline_stopped --> Stopped
                                                           |             |
                                                           |             +--> Starting (restart)
                                                           +-- waits for outstanding finalizers

Starting / Buffering / Saving -- subsystem fault --> Faulted -- retry --> Starting
```

The visible state has deliberate precedence:

- `Starting` covers a full pipeline start or an in-progress targeted subsystem retry.
- `Saving` means the live replay pipeline is healthy and at least one finalization job exists.
- `Stopping` hides `Saving` while capture shuts down, but outstanding jobs remain in the status list.
- `Faulted` preserves active jobs and the last active pipeline summary for diagnosis.
- `Stopped` is reached only after the pipeline has stopped and all accepted finalizers have completed.

Pipeline and finalizer completion can arrive in either order during stop. Both orders are tested and
produce the same final state.

## Serialized event-loop contract

Coordinator methods are non-blocking but intentionally not internally synchronized. One service
event loop must serialize UI/IPC commands and subsystem completion events before invoking it.
`status()` returns an independent copy for publication to clients.

`RecorderPorts` is the integration boundary. It receives commands to start/stop the pipeline, apply
live settings, finalize one snapshot, or retry one subsystem. Port callbacks are `noexcept` and are
invoked only after state mutation. Implementations must enqueue or forward work and must not call back
into the coordinator synchronously. This prevents reentrant transitions and leaves OS IPC/threading
policy outside the state machine.

## Settings revisions

Every `RecorderConfiguration` has a nonzero, monotonically increasing revision. Status exposes both:

- `desired_settings_revision`: newest accepted user/service configuration;
- `active_settings_revision`: revision confirmed by the running pipeline.

The coordinator never claims a revision active merely because it dispatched an action.

For `LiveCompatible` changes, one settings application is in flight at a time. Newer revisions are
coalesced; after the current revision is confirmed, only the newest desired revision is dispatched.
For `RestartRequired` changes, the pipeline stops and restarts using the newest revision available
when stop completes. A change arriving during start is applied live after start or causes an immediate
controlled restart according to its disposition.

The caller determines whether a change is live-compatible based on subsystem capabilities. It must
not label a resolution, codec, track topology, or target change live-compatible unless every affected
implementation supports it without silently changing the request.

Completion events carry an `ActivePipelineSummary`, including actual target, audio tracks,
microphone, encoder, adapter, codec, dimensions, and FPS. A mismatched revision is rejected without
mutating state.

## Overlapping clip saves

Each accepted save request receives distinct request and finalization-job IDs. A `FinalizationJob`
captures duration, active settings revision, and target ID at admission, then is sent to the finalizer
port. Multiple jobs may overlap and complete in any order while buffering continues.

`maximum_concurrent_finalizations` is a hard admission bound. When full, a new request returns
`QueueFull`, increments the rejection counter, and dispatches no work. There is no hidden unbounded
pending queue. A production caller may surface “clip queue busy” or retry only after a status update
shows capacity.

One clip failure increments `saves_failed` and records `last_save_error`; it does not fault capture or
discard other jobs. The finalizer should separately call `report_fault(Finalizer, ...)` when its whole
subsystem is unhealthy.

## Fault and retry behavior

Faults identify capture, audio, encoder, replay, finalizer, or storage and retain user-facing and
technical detail. A fault explicitly states whether retry is safe.

There is no timer or automatic retry in this component. The service/UI calls `retry_fault` after its
chosen backoff or device-change signal. The coordinator:

1. verifies retryability and the configured attempt bound;
2. increments and exposes the attempt count;
3. dispatches a targeted `retry_subsystem` port action with the latest desired configuration;
4. waits for a matching `retry_completed` event.

Success restores `Buffering` or `Saving`. Failure returns to `Faulted` and permits another explicit
attempt only while budget remains. A fatal fault and an exhausted fault return `RetryUnavailable`.
Settings can advance during a retry: the retry completion is matched to the revision it was dispatched
with, then a newer live revision is applied or a controlled restart begins.

An explicit stop cancels pending restart/retry intent. If a faulted pipeline reports that it already
stopped, the fault remains inspectable until stop clears it.

## Status and invariants

`RecorderStatus` is suitable for an IPC status message and contains:

- monotonically increasing generation;
- state and pipeline/restart/retry flags;
- desired, applying, and active settings revisions;
- active target/audio/encoder summary;
- all accepted finalization jobs;
- current structured fault and retry availability;
- accepted/rejected/completed/failed save counters;
- last per-clip failure detail.

Core invariants are:

- no save is admitted outside `Buffering`/`Saving`;
- admitted jobs never exceed the configured bound;
- saving never stops or restarts capture by itself;
- active settings change only on matching subsystem confirmation;
- `Stopped` has no expected pipeline and no active finalization jobs;
- retry attempts cannot exceed the configured bound;
- invalid or mismatched events dispatch no port action.

## Scripted diagnostic

`naddle-recorder-doctor` runs without devices or media I/O. Its fake ports print a script containing:

- configuration and start;
- two overlapping saves plus an expected queue-full rejection;
- live settings application while saving;
- an audio fault and successful targeted retry;
- out-of-order success/failure finalizer completion;
- clean stop.

It exits successfully only when the final state and all counters match the expected script.

## Build integration

Add `src/recorder_coordinator.cpp` to `naddle_engine`, add `apps/recorder-doctor` from the root CMake
file, and create a `naddle_recorder_coordinator_tests` target from
`tests/recorder_coordinator_tests.cpp`. Link both executables to `Naddle::Engine`, apply
`naddle_set_warnings`, and register the test with CTest. The coordinator uses only the C++20 standard
library and needs no additional link libraries.
