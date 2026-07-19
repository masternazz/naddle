# Native desktop and tray controller

`naddle-desktop` is a minimal native Win32 shell for controlling the recorder before the polished
WinUI interface is ready. It is intentionally a controller: it contains no screen capture, audio,
encoding, replay-buffer, or file-finalization logic.

## Visible state and actions

The notification-area tooltip and icon reflect connecting, stopped, buffering, saving, unavailable,
and faulted states. The status window shows the same state, saved-clip count, and actionable recorder
or command errors.

The tray popup, keyboard-accessible Recorder menu, and status-window buttons expose:

- Open Naddle Status;
- Start Buffering;
- Stop;
- Save the previous 30, 60, or 120 seconds;
- Exit.

Closing the status window hides it while the tray controller continues. Exit removes the tray icon
before terminating. The app restores the icon after Explorer recreates the taskbar.

## Recorder connection

A background controller uses the existing current-user named-pipe client and protocol. Requests have
bounded deadlines and never block the window thread. The controller polls status, reconnects
automatically, serializes a bounded command queue, validates response kinds and request IDs through
the protocol layer, and surfaces server rejections. Recorder actions are disabled when disconnected
or invalid for the current state.

No capture component is linked or instantiated by the desktop source. The recorder process remains
the sole owner of buffering and clip saves.

## Windows behavior

- A per-session named mutex permits one controller instance. A second launch activates the existing
  status window and exits.
- Per-monitor-v2 DPI awareness and `WM_DPICHANGED` relayout keep native controls usable when moving
  between displays.
- The window follows the Windows light/dark app preference for its non-client frame and uses system
  colors and controls for accessibility/high-contrast compatibility.
- Tray activation supports mouse and notification-area keyboard selection. Menu labels include
  access keys and the visible window has normal tab navigation.
- Named-pipe work runs on a dedicated thread with clean, idempotent shutdown.

Installer integration and start-with-Windows behavior are intentionally deferred. The controller
does not create registry autorun entries or scheduled tasks.

## Diagnostic mode

Run `naddle-desktop.exe --diagnostic` to display the window/tray state, attempt recorder connection,
and exit automatically after 1.5 seconds. With no recorder it must show an unavailable/reconnecting
state; with the recorder running it shows the current state. The normal app has no automatic exit.
