# On-screen overlay (design, 2026-12-04)

The owner wants something small on top of the game, plus a panel on a key like Steam's Shift+Tab, and above all
it must not be in the way.

## What it is

**Dot and message.** A dot of about 10 px (scaled with the display) near the edge of one corner, with the same
meaning as the tray icon: green ready, red recording, amber needs attention, grey paused. After a save it opens for
2.5 seconds into a small message, "Clip saved, last 60 seconds", and closes to the dot again. Other messages: marker
added, recording started and saved, recording stopped and why. Two switches: show the dot, show messages.

**Quick panel.** Opens and closes with its own hotkey (none is set until the user picks one or switches the panel on;
suggested Ctrl+Shift+F7). About 310 px wide in the same corner: the state and game, save buttons for the saved
lengths, start or stop recording, pause, the volume of each sound channel, and "Open Naddle". Esc, the hotkey or a
click elsewhere closes it, and the game gets the focus back.

## Rules

- **Off until the user turns it on** in Settings. A game profile can switch it off for that game.
- The dot and the message never take focus, mouse or keyboard, and never cover the middle of the screen. Corner is
  a setting (top right by default). The window is only as large as what it shows.
- Only the panel takes the focus, and only after its key was pressed. While it is open the recording goes on as if
  the game were still in front: no black picture, no pause.
- Nothing is drawn inside a game. These are ordinary windows of `naddle-host.exe`, solid, not layered, not
  transparent, no hooks, no injected code, no raw or simulated input, `WS_EX_TOPMOST` only in the overlay module.
  `scripts/check-anticheat.ps1` allows it there and nowhere else. It appears over borderless and windowed games,
  and not over exclusive full screen, where it simply is not seen.
- The overlay shows only while a game is being kept, on the display the game is on.
- It should not be in the clips. Window capture does not include it. If a capture mode records the whole display,
  say so in Settings instead of hiding the window from capture: that flag is something cheats use.
- No web view. The recorder draws it, and with the overlay off it costs nothing. Budget with it on: under 5 MB and no
  measurable processor time while the dot is still.
- Flat, the colours of the app, no shadow, glow or gradient. Text in plain words. Respects the Windows settings for
  text size and for animations.

## Limits to say out loud

No anti-cheat has been tested with it. Some are strict about any window on top of a game, which is why it is off.
