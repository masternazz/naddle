# Foreground game detection

Naddle detects the active application using normal Windows foreground-window APIs. It combines an
out-of-context `EVENT_SYSTEM_FOREGROUND` hook with a low-rate polling fallback. It does not inject
code into games, install a keyboard hook, read command lines, collect window-title text, retain a
focus-history database, or upload activity.

## Privacy-conscious metadata

An eligible observation contains only the local executable path and filename needed for profile
matching, process ID, opaque window handle, window bounds, and a fullscreen hint. Window titles are
never copied into the observation or diagnostic output.

The detector ignores:

- Naddle's own process and `naddle-*` tools;
- Windows shell/desktop/taskbar surfaces and known system host processes;
- invisible, cloaked, child, tool, empty, and non-application owned windows;
- windows whose executable identity cannot be queried safely.

Focusing an ignored surface cancels an unconfirmed candidate but does not force the recorder away
from its last stable selection.

## Debouncing

A foreground candidate must remain unchanged for the configured debounce interval before an event
is emitted. A rapid A-to-B switch restarts the interval for B. Returning to the already emitted
application produces no duplicate event. The live watcher rechecks the actual foreground window at
the debounce deadline so a missed event cannot publish a stale candidate.

Events use a bounded oldest-drop queue. The watcher owns its Windows hook, timer, and message loop on
one thread; `stop()` wakes that thread, removes the hook and timer, and is safe to call repeatedly.
If the event hook is unavailable, startup reports a warning and polling remains active.

## Profile-switch policy

Stable executable observations are resolved against configuration profiles using Windows ordinal,
case-insensitive comparison. An exact full executable path always wins before a filename match. An
unmatched application explicitly selects the fallback/default settings.

The pure switch policy returns one of four actions:

- no change;
- apply a matched profile;
- apply fallback settings;
- defer the desired selection until protected clip finalization ends.

During a protected finalization interval the decision includes the desired settings and exact retry
delay, but it never applies the switch. This prevents encoder/audio reconfiguration from interrupting
an in-progress replay save.

## Diagnostic

`naddle-game-doctor` prints the current executable filename or privacy-safe ignore reason, then
watches stable foreground applications for two seconds. It never prints window-title text and calls
`stop()` twice to exercise idempotent cleanup.
