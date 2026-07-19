# Global replay hotkeys

Naddle uses the Windows `RegisterHotKey` API. It does not install a low-level keyboard hook and
cannot observe or store arbitrary key presses. Windows sends Naddle a message only when one of the
configured replay shortcuts is pressed.

## Default shortcuts

| Shortcut | Replay action |
|---|---:|
| `Ctrl+Shift+F8` | Save the previous 30 seconds |
| `Ctrl+Shift+F9` | Save the previous 60 seconds |
| `Ctrl+Shift+F10` | Save the previous 120 seconds |

Each shortcut has a unique action ID and duration. More bindings can be configured, up to 128.
Replay durations from one second through six hours are accepted; practical maximums should also be
limited by the replay-buffer settings.

## Validation and safety

- Letters, numbers, and navigation keys require a modifier so Naddle cannot claim a normal typing
  key globally.
- Function keys may be used without modifiers, except `F12`. Windows permanently reserves `F12`
  for debuggers.
- Duplicate action IDs and duplicate shortcuts are rejected.
- Unknown keys, modifier bits, zero durations, and durations over six hours are rejected.
- `MOD_NOREPEAT` is always enabled, so holding a shortcut produces one request instead of flooding
  the replay queue.

Registration is transactional. If another application already owns one shortcut, Naddle unregisters
the other shortcuts from that attempt and reports which chord conflicted. The user can close the
other application or choose a different shortcut before retrying.

## Event delivery

The hotkey manager owns a dedicated Windows message thread. Valid `WM_HOTKEY` messages become replay
events containing the action ID and requested duration. Events use a bounded, oldest-drop queue so a
stalled UI cannot grow memory indefinitely. The manager can be started again after stopping, and
calling `stop()` more than once is safe.

## Diagnostic

Build and run `naddle-hotkey-doctor`. It registers the three defaults for ten seconds and prints any
replay requests it receives:

```powershell
naddle-hotkey-doctor.exe
```

Pass a duration from 1 through 60 seconds to change the diagnostic window:

```powershell
naddle-hotkey-doctor.exe 20
```

If registration fails, the diagnostic reports an actionable conflict without falling back to key
logging.
