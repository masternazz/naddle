# Music track and choosing apps for a track (0.7)

## Why

With "Separate tracks for game, voice chat and microphone" on, a clip has a Game track (the program being recorded),
a Voice chat track (the first running program of the voice chat list, Discord.exe by default) and the Microphone.
Everything else, such as Spotify, is on no track at all. Windows records either one program (with its child
processes) or a whole output device; it cannot record "everything except the game and Discord", so other sounds can
only be added one program per track.

Programs are named by typing their file names ("Discord.exe"), one per line. People do not know these names.

## What 0.7 adds

1. **A Music track.** Automatic mode with separate tracks gets a fourth track, Music, from a list of music programs
   (`music_programs`, `Spotify.exe` to start), recorded the same way as Voice chat: the first running program of the
   list. Tracks in a clip: Game, Voice chat, Music, Microphone. An empty list means no Music track.
2. **Apps playing sound now.** Wherever a list of programs is edited (voice chat programs, music programs, and a
   program channel under "My own channels"), a row of buttons offers the programs Windows lists as playing sound right
   now, as in the Windows volume mixer. A click adds that program's file name to the list. Typing still works.
3. **The note says what is left out.** Under the separate-tracks switch: programs on neither list are not recorded
   while a game is recorded; add them to a list to keep them.

## How

- `naddle_windows::playing_programs() -> Vec<String>`: the audio sessions of every active output device
  (`IMMDeviceEnumerator`, `IAudioSessionManager2::GetSessionEnumerator`), each session's process id, its file name
  from `QueryFullProcessImageNameW` (`PROCESS_QUERY_LIMITED_INFORMATION`, as `foreground.rs` already does). Without
  Naddle itself, the system sounds session (process 0) and duplicates; sorted. This is the documented Windows audio
  API the volume mixer uses: no hooks, no injection, no other-process memory.
- Tauri command `playing_programs`, `api.playingPrograms(): Promise<string[]>`, asked when the Sound page opens and
  by a "Look again" button; the demo returns a fixed list.
- `RecorderSettings.music_programs: Vec<String>`, `#[serde(default = ...)]` giving `["Spotify.exe"]`, so a 0.6
  config gains the Music track. `plan_audio` adds `Music` after `Voice chat` when the list has a name in it.
- Studio: one `ProgramPicker` component (the list field plus the buttons) used in the three places.
- A track for a program that is not running is silent, as Voice chat already is.

## Not in 0.7

- Several programs mixed into one track (a track records the first running program of its list). Add it when
  someone needs two music programs at once.
- "Everything else" as a track: Windows has no capture for it.

## Done

All automated checks pass. The VM check plays a tone from a stand-in music program while a game window and a stand-in
voice program play their own tones, saves a clip and finds the music tone on the Music track and in the mix only (the one-device stems test
is the model). `VALIDATION.md` records what the VM showed; nothing is claimed for a real game until the owner has
tried it.
