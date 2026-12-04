Naddle V3 (alpha)
=================

Naddle keeps the last couple of minutes of your game in memory and saves them to a clip when you
ask. Nothing leaves your computer.

Install
  Double-click install.cmd. It installs for your account only, adds "Naddle V3" to the Start
  menu, starts the recorder, and starts it again each time you sign in.

  To skip starting at sign-in:    powershell -ExecutionPolicy Bypass -File install.ps1 -NoAutostart
  If you also have Naddle V2:     powershell -ExecutionPolicy Bypass -File install.ps1 -ReplaceV2

Save a clip
  Ctrl+Shift+F8   last 30 seconds
  Ctrl+Shift+F9   last 60 seconds
  Ctrl+Shift+F10  last 120 seconds
  Or press "Save replay" in Naddle V3, or use the tray icon.

  Clips go to Videos\Naddle\clips. V2 settings can be imported on the Settings page.

If the recorder is not running
  %LOCALAPPDATA%\Naddle\v3\recorder.log lists when it started and why it ended. A start without
  an end means that Windows shut down or the program was killed.

Remove
  Settings > Apps > Installed apps > Naddle V3 > Uninstall. Clips and settings are kept.

These files are not code-signed, so Windows SmartScreen may warn the first time.
