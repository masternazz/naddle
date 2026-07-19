# Process audio isolation

Naddle's process-audio diagnostic uses Windows Application Loopback. It captures the render streams
belonging to a selected root process and its descendants, or the complementary system mix that
excludes that process tree. It does not inject DLLs, install audio hooks, or inspect another
process's memory.

Application Loopback requires Windows 10 build 20348 or newer. Older builds report the explicit
`unsupported` state instead of falling back to an unsafe capture technique. The Windows API is
documented in Microsoft's [Application loopback sample][sample] and
[`PROCESS_LOOPBACK_MODE` reference][mode].

## Engine contract

`naddle::audio::ProcessCaptureSession` accepts one or more `ProcessCaptureTarget` entries. Each
entry has an application-owned numeric track ID, a root process ID, and include-tree or exclude-tree
mode. Every target owns an independent shared-mode WASAPI stream.

The session publishes only `ProcessAudioPacket` metadata into an oldest-drop bounded queue. The
capture buffer's sample pointer is never dereferenced, copied, returned, or persisted by this
diagnostic. Metadata contains:

- track and root process IDs;
- frame count and endpoint frame position;
- a receive time from `std::chrono::steady_clock`;
- the endpoint audio engine's QPC timestamp converted from 100-nanosecond units to nanoseconds;
- silent, discontinuity, and timestamp-error flags.

Concurrent shared-mode streams use the same Windows audio-engine QPC epoch, so the endpoint
monotonic timestamps are suitable for cross-track alignment. A timestamp marked with
`timestamp_error` must not be used for alignment.

The virtual client can return `E_NOTIMPL` from `IAudioClient::GetMixFormat`. In that supported case,
Naddle follows the Microsoft sample's explicit-format path and requests canonical 48 kHz stereo
float with audio-engine conversion. When `GetMixFormat` succeeds, the reported format is preferred.

Track status is explicit: `starting`, `capturing`, `discontinuity`, `unsupported`, `access_denied`,
`process_exited`, `faulted`, or `stopped`. A discontinuity remains visible until the next clean
packet. Statistics retain the total discontinuity count after that transition.

Privacy is intentionally narrow. The engine and doctor retain process IDs because they are needed
to configure Windows, but do not query or log window titles, executable command lines, or captured
audio data.

## Routing isolated and remaining-system tracks

Use `plan_process_audio_routes` before opening streams. With one selected process tree and a
remaining-system track, the plan creates complementary Application Loopback streams:

1. include the selected process tree for its isolated track;
2. exclude the same process tree for the remaining-system track.

This prevents the isolated audio from being present in both tracks. With no isolated tree, the
remaining-system track uses ordinary endpoint loopback.

Windows Application Loopback can exclude one root process tree per stream; it cannot express the
union of several excluded trees. Consequently, a request for multiple isolated trees plus one
remaining-system track returns `multiple_remaining_exclusions_unsupported`. Naddle must not replace
that failure with ordinary endpoint loopback, because doing so would duplicate every selected
process into the remaining-system mix. Multiple isolated tracks are supported when the remaining
system track is disabled.

The caller should choose non-overlapping root process trees. A pure routing plan cannot determine
whether one configured process is currently a descendant of another.

## Diagnostic

After integration, run:

```powershell
naddle-process-audio-doctor.exe --pid 1234 --seconds 10
naddle-process-audio-doctor.exe --pid 1234 --pid 5678 --seconds 10
naddle-process-audio-doctor.exe --pid 1234 --remaining --seconds 10
naddle-process-audio-doctor.exe --pid 1234 --exclude --seconds 10
```

With no `--pid`, the doctor targets itself and asks Windows to play a looping system sound alias. It
still discards all captured samples and reports packet, frame, silence, discontinuity, timestamp,
and queue-overflow counters. Silence is a valid result when the target tree owns no active render
stream.

[sample]: https://learn.microsoft.com/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/
[mode]: https://learn.microsoft.com/windows/win32/api/audioclientactivationparams/ne-audioclientactivationparams-process_loopback_mode
