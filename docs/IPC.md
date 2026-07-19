# Recorder IPC

Naddle's UI and recorder are ordinary processes in the signed-in user's Windows session. The IPC
layer does not install a Windows service, use an administrator account, or request elevation.

## Security boundary

The recorder owns `\\.\pipe\Naddle.Recorder.v1`. It creates one local named-pipe instance with:

- `PIPE_REJECT_REMOTE_CLIENTS`, preventing network pipe access;
- a protected discretionary ACL containing only the process user's SID;
- a second SID comparison after `ImpersonateNamedPipeClient`;
- non-inheritable handles and `FILE_FLAG_FIRST_PIPE_INSTANCE`.

The ACL is an identity boundary, not an authorization boundary between apps belonging to the same
user. Another process running as that user can send commands. Commands must therefore remain
bounded and must never accept arbitrary paths, executable names, handles, or serialized objects.

## Wire format

Every integer is unsigned and little-endian. The fixed header is 24 bytes:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | Magic `NADL` |
| 4 | 2 | Header size (`24`) |
| 6 | 2 | Protocol version (`1`) |
| 8 | 2 | Message kind |
| 10 | 2 | Reserved flags (`0`) |
| 12 | 4 | Payload byte count |
| 16 | 8 | Nonzero request ID |

Payloads are limited to 4,096 bytes and a complete frame to 4,120 bytes. The transport reads into a
fixed-size buffer, validates the declared length, and only then constructs a `Message`. Trailing,
partial, oversized, unknown-version, and nonzero-reserved-field frames are rejected.

## Version 1 messages

| Kind | Request payload | Response |
| --- | --- | --- |
| Hello | Minimum and maximum version (`u16`, `u16`) | Selected version and capabilities |
| Status | Empty | Recorder state, settings revision, saved-clip count |
| Start buffering | Empty | Command result |
| Stop buffering | Empty | Command result |
| Apply settings | Nonzero settings revision (`u64`) | Command result |
| Save clip | Duration in milliseconds (`u32`) | Command result |

Save duration is constrained to 1 millisecond through 1 hour. Result text is diagnostic-only and is
truncated to 512 bytes. Settings data stays in the per-user settings store; IPC sends only its
monotonically increasing revision.

## Requests, retries, and shutdown

Each transaction uses a fresh connection and one request/response pair. The client uses overlapped
I/O with one total deadline and cancels pending I/O when it expires. This makes UI shutdown bounded
even when the recorder is unresponsive.

The server keeps a bounded cache of request IDs. Repeating the same frame returns the cached response
without executing the command again, including across reconnects. Reusing an ID for different bytes
returns `duplicate_request_id`. This makes retrying Save Clip safe after a disconnect.

Server shutdown cancels its synchronous pipe operation, wakes a connect race, joins the worker, and
closes the pipe. A second server cannot take over the same name while the first instance exists.

## Diagnostics

`naddle-ipc-doctor` defaults to a loopback test using a process-unique pipe. It negotiates version 1,
reads status, applies revision 42, starts buffering, retries the same Save Clip request, verifies that
the clip count increased once, rejects a changed command reusing that request ID, and stops cleanly.
`--server` and `--client` provide a manual two-process test using the standard pipe name.
