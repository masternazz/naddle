# Audio channels, mic clean-up, Advanced tab and clip editor

Approved by the owner on 2026-12-03. Research: `docs/v3/RESEARCH-AUDIO-EDITOR.md`, `RESEARCH-MIC.md`,
`RESEARCH-ADVANCED.md`. Build plan: `docs/superpowers/plans/2026-12-03-audio-channels-and-editor.md`.

## Goal

Streamers route programs to separate virtual devices (the owner uses SteelSeries Sonar: Gaming, Chat, Media,
Aux, Microphone). Naddle records each as its own track, lets people turn each one off or keep it out of the
main sound, cleans up the microphone, and has a small optional editor. People who want none of it see no change.

## 1. Channels and mixer

- Up to 8 channels. Each has a name and a source: the game, chosen programs, an output device, or an input device.
- **Record** off: the source is not opened at all. **In mix** off: it has its own track, but is not in track 1.
- **Volume** 0-200% changes the mix only. A channel's own track is always what was captured.
- Record, In mix, Volume and Delay change while recording, without restarting the buffer. Adding, removing,
  reordering or changing a source restarts it.
- An empty channel list is **Automatic**: today's game, voice chat and microphone plan.
- Track order in the file never moves: track 1 is the mix, then every channel in list order. A channel that is
  recorded but silent still has a (silent) track. A channel that was off for the whole clip has none. With one
  channel there is no mix track. This makes "Music is always track 4" true in DaVinci Resolve.
- A channel marked as the microphone (`voice`) is the only sound kept while privacy hides the game, and the only
  one the mic clean-up touches. Other input devices can carry music (Voicemeeter B2), so this is a choice, on by
  default for input devices.
- Studio has a Mixer on the Replay page with a level bar per channel, and offers "Use my Sonar channels" when it
  sees known virtual devices (Sonar, Voicemeeter, Wave Link).
- The order and names are kept beside the clip, so the editor can show them. The MP4 itself has no track names.

## 2. Mic clean-up (all off by default)

Order: high-pass (80 Hz, only with suppression on), gain, noise suppression (`nnnoiseless`, RNNoise), gate,
limiter (-1 dB ceiling, whenever gain or suppression is on). The delay it adds is taken off the timestamps, so
the voice stays in line with the picture. "Measure my room" records 3 quiet seconds in Studio, in memory only,
and sets the gate. The cleaned sound is what is recorded. Studio says to leave it off when Sonar, NVIDIA
Broadcast or Krisp already cleans the same microphone.

## 3. Advanced tab

Settings gets three tabs: General, Sound, Advanced. Advanced holds: mic clean-up; delay per channel
(-500 to 500 ms); mouse cursor on/off (on); bitrate variable/steady (variable); keyframe every 1, 2 or 4 s (2);
start with Windows; storage limit (off). Over the limit, the oldest clips that are not favorites go to the
**Windows Recycle Bin** after a save. Naddle never deletes a file permanently: if Windows cannot recycle it, the
file stays and the user is told. Naddle pops up a message when recording stops by itself or cannot go on.

Left out on purpose: encoder presets, B-frames, colour settings, process priority, GPU choice, command lines.

## 4. Editor

Opens from a clip in the Library; nothing of it runs otherwise, and it runs in Studio, never in the recorder.
- Cut the ends, split, remove middle parts, undo. One timeline row with a waveform per channel.
- Per channel: volume and In mix (both change the new mix only), Mute (the channel is left out of the new clip
  completely), and Clean up voice. Live preview of all of it.
- **Full quality copy:** video is not re-encoded. Every kept part starts at the keyframe at or before the chosen
  point, so it can start up to one keyframe interval early; the editor shows where. Keeps separate tracks.
- **Sharing export:** exact cuts, H.264 with the mix only, height 1080/720/480, shape original, vertical 9:16 or
  square with a movable centre, and an optional size limit (20 MB to start with, Discord's free limit in 2026).
  Never larger than the limit. Progress and cancel.
- Always writes a new file. The original is never changed.

Left out: text, music, transitions, speed, effects, joining clips.

## Safety rules

- **Anti-cheat:** no DLL injection, hooks (`SetWindowsHookEx`), raw or simulated input, reading or writing another
  process's memory, or overlay drawn into a game. A process may only be opened with
  `PROCESS_QUERY_LIMITED_INFORMATION`. Capture stays Windows Graphics Capture and WASAPI; hotkeys stay
  `RegisterHotKey`. `scripts/check-anticheat.ps1` fails the build check if a forbidden call appears.
- No clip, setting or sound leaves the PC.
- Old settings files load unchanged; `schema_version` stays 1.
- Flat design: no gradients, glow, shadows or glass.

## Done when

All automated checks pass; `bench` shows no dropped frames with 8 channels plus suppression on; eight-track files
open with the right order; generated tones prove routing, mix, volume, mute, delay and cuts (sound and picture
within 20 ms); an export never exceeds its size limit; the editor is driven in the real Studio; memory and CPU
with channels off match `PERFORMANCE.md`.
