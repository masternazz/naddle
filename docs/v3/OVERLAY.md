# On-screen overlay (2026-12-04)

The owner wants something small on top of the game, plus a panel on a key like Steam's Shift+Tab, and above all
it must not be in the way.

## What it is

**Dot and message.** A dot of about 10 px (scaled with the display) near the edge of one corner, with the same
meaning as the tray icon: green ready, red recording, amber needs attention, grey paused. After a save it opens for
2.5 seconds into a small message, "Clip saved, last 60 seconds", and closes to the dot again. Other messages: marker
added, recording started and saved, recording stopped and why. Two switches: show the dot, show messages.
While a session recording runs, the dot is red and shows "REC 12:34" (1:02:03 from the first hour) beside it,
repainted only when the text changes; with the dot switched off, or the overlay off, nothing is shown.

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
- It should not be in the clips. Window capture does not include it. While a whole display is recorded there is no
  game to follow, so there is no overlay either, and Settings says so. The windows are never hidden from capture: that
  flag is something cheats use.
- No web view. The recorder draws it, and with the overlay off it costs nothing. Budget with it on: under 5 MB and no
  measurable processor time while the dot is still.
- Flat, the colours of the app, no shadow, glow or gradient. Text in plain words. Respects the Windows settings for
  text size and for animations.

## How it is built

The windows live on the tray's thread and are brought up to date with the tray, twice a second. With the overlay off,
or without a game, none of them exists.

- **One window for the dot and the message.** It cannot be activated, and its shape is cut to the dot. Only a layered
  window can let a click through to another program, so this one does something else: as soon as the mouse is over it,
  it hides, and it comes back within half a second after the mouse has left. A press that comes without any
  movement before it, as from a touch screen, can still land on the dot and is lost. The same goes for a game that holds
  the mouse in a corner of the screen: the dot stays away while it is there.
- **Messages.** A long one stays for up to 8 seconds. A message seen here is not shown as a Windows notification as well. If the overlay cannot be seen at
  that moment, the notification comes as before. With an exclusive full screen game both are used.
- **The panel** uses real Windows buttons and sliders, drawn in the app's colours, so that Tab, the arrows, Enter, Esc
  and Narrator work as elsewhere. It opens only while the game is in front, and it closes when another window is.
- **The game still counts as in front** while exactly this panel has the focus and the recorded window is the game it
  was opened over, and for at most one second while the focus passes between the two and Windows names no window at
  all. No other window gets this.
- **Volumes** are written to the settings file as Studio's mixer writes them: read again, one number changed, saved.
  Studio keeps them when it saves a settings page that was opened before.

## Limits to say out loud

No anti-cheat has been tested with it. Some are strict about any window on top of a game, which is why it is off.

Windows may put the picture together itself while another window is on top of a borderless game, which can cost a little
delay. This has not been measured. A game that minimises itself when it loses the focus does so for the panel too.

Some games keep the focus and Windows then refuses it to the panel (seen with Valorant). Naddle does not fight a game
for the focus: the panel stays shut and the dot says "This game keeps the focus, so the panel cannot open. Your keys
still work." The dot, messages and hotkeys work as usual there. `scripts/vm/panel-test.ps1` checks this with a stand-in
game (`locked-game.ps1`) that locks the foreground.
