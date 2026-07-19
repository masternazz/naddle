# Recorder runtime command dispatcher

`naddle::runtime::RecorderRuntimeDispatcher` connects the validated v1 service protocol and replay
hotkey events to `RecorderCoordinator`. It is a command boundary, not a media pipeline or transport:
it performs no capture, device access, file I/O, IPC reads/writes, threads, timers, or sleeps.

## Integration boundary

```text
named-pipe transport                  HotkeyManager event
  validated service::Message                 |
             |                               |
             +------ RecorderRuntimeDispatcher
                              |
             settings source + RecorderCoordinator
                                      |
                              RecorderPorts actions
```

The service event loop serializes `dispatch`, `dispatch_hotkey`, and coordinator subsystem events.
The settings source is injected and resolves the revision stored by the desktop process. Recorder
ports remain injected at coordinator construction, so deterministic tests use only fakes.

## Protocol command mapping

| Request | Runtime behavior | Response |
| --- | --- | --- |
| Hello | Intersects the requested range with protocol v1 | Hello acknowledgement and capabilities |
| Status | Maps a sanitized coordinator snapshot | Protocol status response |
| Apply settings | Loads, validates, converts, and stages the exact revision | Command result |
| Start buffering | Calls coordinator `start` | Command result |
| Stop buffering | Calls idempotent coordinator `stop` | Command result |
| Save clip | Rounds milliseconds up to replay seconds and requests a bounded save | Command result |

Hello advertises status, revisioned settings, replay saves, and hotkey-dispatch integration.
Response-only message kinds received as requests return `malformed_request`.

Coordinator errors map to the protocol's stable v1 result codes. Missing, invalid, or stale stored
settings map to `invalid_settings_revision`; save duration errors map to `invalid_duration`; user
state/queue conflicts map to `invalid_state`; impossible internal completion/ID failures map to
`internal_error`. Result text is sanitized, diagnostic-only, and bounded by the protocol limit.

## Settings revisions and model conversion

Apply Settings carries only a nonzero revision. `RuntimeSettingsSource` returns the associated
`AppSettings` plus whether the change is live-compatible or restart-required. The dispatcher runs
the shared settings validator before the coordinator sees it.

Conversion preserves internal selectors for subsystem ports:

- capture mode and target ID;
- enabled compatibility/game/microphone/voice/music/system track names;
- microphone device selector;
- encoder preference, codec, resolution, and FPS.

Those selectors never appear in the sanitized runtime or protocol status. The settings source owns
persistence and revision lookup; this layer does not accept a settings path or serialized settings
document over IPC.

The command result's applied-revision field reports the desired revision accepted by the coordinator.
It does not claim that an asynchronous pipeline has already confirmed the revision. Status exposes
desired and active revisions separately through the richer sanitized snapshot; protocol v1 exposes
the desired revision in its single revision field.

## Replay-safe request behavior

The named-pipe transport already keeps a bounded cache of request frame/response pairs. The runtime
dispatcher independently preserves the same handler contract, which is useful for direct embedding
and tests:

- Repeating the same version, kind, request ID, and payload returns the original cached response.
- The command is not re-run, so Save Clip cannot enqueue a second finalization job after a lost
  response.
- Reusing a cached request ID with different message content returns `duplicate_request_id` and has
  no side effect.
- Cache capacity is bounded; oldest entries are evicted.

Exact Status retries intentionally replay the original status response. A caller wanting fresh state
uses a new request ID, as required by the transport contract.

## Hotkey dispatch

`dispatch_hotkey` validates nonzero action ID and a positive configured duration within the runtime
bound, then calls the same bounded coordinator save path used by IPC. It returns the hotkey action ID,
coordinator request/job IDs, acceptance flag, and coordinator error. Thus hotkeys and IPC share queue
pressure and recorder-state behavior instead of maintaining separate save queues.

The monotonic hotkey timestamp is retained by the input layer for diagnostics but is not treated as a
request to backdate the replay range. Clip duration selects recent history at coordinator/replay
snapshot time.

## Sanitized status

Protocol v1 status contains only state, desired settings revision, and completed clip count. The state
mapping is direct except coordinator `Stopping`, which maps to protocol `starting` because v1 has no
generic transitional/stopping value; it must not claim the recorder is already stopped.

`SanitizedRuntimeStatus` additionally exposes:

- status generation and desired/active revisions;
- active finalization count and completed/failed counters;
- whether a target exists and its generic kind only;
- audio track count;
- codec, dimensions, FPS, and hardware-encoder flag;
- fault subsystem, retry metadata, and control-character-sanitized user summary.

It deliberately omits target ID/title, application selectors, microphone/device IDs, encoder and
adapter names, clip paths, per-job target IDs, last save detail, and technical fault detail.

## Scripted doctor

`naddle-recorder-runtime-doctor` runs a fake settings source and recorder ports. It negotiates hello,
applies revision 42 twice with one settings load, starts twice with one start action, confirms the
pipeline, handles one hotkey and one replay-safe IPC save, rejects a changed command reusing the save
request ID, completes both jobs, checks sanitized/protocol status, and stops. It performs no media or
transport I/O.

## Build integration

Add `src/runtime_command_dispatcher.cpp` to `naddle_engine`, add
`apps/recorder-runtime-doctor` from the root CMake file, and create a
`naddle_runtime_dispatcher_tests` target from `tests/runtime_dispatcher_tests.cpp`. Link both
executables to `Naddle::Engine`, apply `naddle_set_warnings`, and register the test with CTest.

The runtime source depends on the existing settings, service protocol, recorder coordinator, and
hotkey event headers/implementations. It introduces no additional libraries.
