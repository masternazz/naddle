# V3 performance: bench results

Machine: Ryzen 9 7950X3D, RTX 3090 (the AMD runs use the processor's integrated Radeon).
Command: `naddle-doctor bench 15 --size WxH [--amd|--cpu]`, release build, 60 fps, 20 Mbps, no capture and
no audio. The source is a generated picture drawn with ClearView. Each row is one run, so small
differences are noise. "Frames" counts frames given to the encoder in 15 s (start-up included, so
about 870 is a full run) and, after the slash, frames skipped because the encoder was busy.

| Run | Frames / skipped, before | after | CPU s, before | after | Peak private MB, before | after |
|---|---|---|---|---|---|---|
| 1080p60, RTX 3090 (NVENC) | 865 / 0 | 870 / 0 | 1.28 | 1.02 | 127 | 137 |
| 1080p60, AMD Radeon | 554 / 18 | 882 / 0 | 0.83 | 0.58 | 110 | 113 |
| 1080p60, processor | 888 / 0 | 889 / 0 | 21.67 | 18.78 | 236 | 233 |
| 2160p60, RTX 3090 (NVENC) | 869 / 1 | 871 / 0 | 1.47 | 1.23 | 282 | 257 |
| 2160p60, AMD Radeon | 468 / 44 | 796 / 86 | 0.91 | 1.33 | 205 | 217 |

What changed: fixed ring of six NV12 textures (no per-frame allocation, no per-frame views), no
full-size black texture, waitable timer plus command events in place of the 1 ms poll, BT.709 limited
range tagging, variable bitrate with a 1.5x peak where the encoder accepts it, and the device now
comes from the adapter that owns the display.

Notes:
- AMD file sizes fell from 23 MB (1080p) and 19.5 MB (2160p) to 1.3 MB and 3.4 MB: the encoder now
  runs variable rate, and the generated picture is easy to code. File size is not a quality number.
- The AMD iGPU cannot do 2160p60 in either build; it skips frames, so its CPU figure covers more or
  fewer frames than the baseline row and does not compare directly.
- The processor encoder at 1080p60 still costs about one core's worth of an 8-core budget; capping
  it at 1080p30 and scaling on the GPU is task A2.
- Not measured: idle wakeups per second, GPU load, real capture, pacing jitter of saved clips.

## A2 and A3: output size and compressed audio

Command: `naddle-doctor bench 60` (1080p60, 20 Mbps, RTX 3090 NVENC, two synthetic audio routes: a 440 Hz
and a 660 Hz tone, generated and never played), release build, one run each, so small differences are noise.
"Before" is the A2 commit with the same synthetic routes added to the old PCM path (the buffer held raw
PCM and the save encoded it to AAC and mixed it); "after" holds AAC packets, one encoder per route plus the mix.

| 60 s, 1080p60, 2 audio routes | Frames / skipped | CPU s | Peak private MB | File MB |
|---|---|---|---|---|
| before (PCM buffer, AAC at save) | 3570 / 0 | 5.28 | 292 | 16.75 |
| after (AAC buffer, remux at save) | 3571 / 0 | 3.95 | 201 | 16.75 |

A2: the processor encoder with no height chosen records at most 1080p30 (`bench --cpu --size 3840x2160`
gave 1920x1080 at 30 fps, 3.98 CPU s for 6 s, against 7.77 s at 60 fps with `--height 1080`).
The processor encoder scales and converts on the video processor and reads back only NV12; where there is
none (a plain virtual machine) the scalar BGRA path scales by point sampling while converting. The scalar path
is covered by a unit test, not by a run on a machine without a GPU.
Audio-to-video offset of a saved clip: 0.0 ms measured with a generated click (`mp4.rs` test), decoded
both by the Media Foundation source reader and by ffmpeg. Not measured: real devices.

## A5 to A7: disk buffer, HEVC, HDR, session recording (2026-12-03)

Release build, 60 fps, two synthetic audio routes, one run each. "Frames" is encoded / skipped. Peak MB is
private bytes divided by 1,000,000.

| RTX 3090 | Frames | CPU s | Peak MB |
|---|---|---|---|
| 1080p60, 60 s, memory buffer (two runs) | none skipped | 1.80, 2.06 | 204, 202 |
| 1080p60, 60 s, `--disk` (two runs) | none skipped | 3.05, 2.02 | 213 |
| 1080p60, 20 s | 1170 / 0 | 0.94 | 173 |
| 1080p60, 20 s, `--session` | 1166 / 0 | 1.36 | 177 |
| 2160p60, 12 s: H.264, HEVC, HDR, HDR and HEVC | none skipped | 0.78, 0.78, 0.92, 1.08 | H.264 294, HDR 368 |

| AMD integrated graphics, 10 s | Frames | Peak MB |
|---|---|---|
| 1080p60 H.264 | 586 / 0 | 131 |
| 1080p60 HEVC | 588 / 0 | 133 |
| 1080p60 H.264 from HDR | 588 / 0 | 155 |
| 2160p60 H.264 | 540 / 47 | 248 |
| 2160p60 HEVC | 492 / 95 | 247 |
| 2160p60 HDR scaled to 1080p | 588 / 0 | 225 |

| Quadro P400 (entry card, 2 GB, Xeon W-2265), 10 s | Frames | CPU s | Peak MB |
|---|---|---|---|
| 1080p60 H.264 | 571 / 0 | 0.97 | 170 |
| 1080p60 H.264, `--session` | 583 / 0 | 1.45 | 169 |
| 1080p60 H.264, `--disk`, 30 s | 1783 / 0 | 2.89 | 197 |
| 2160p60 H.264 | 583 / 0 | 1.42 | 286 |
| 2160p60 HEVC | 535 / 44 | 1.31 | 283 |
| 2160p60 HEVC from HDR | 440 / 141 | 1.17 | 349 |
| 2160p60 HDR scaled to 1080p H.264 | 583 / 0 | 1.39 | 256 |
| processor encoder, 1080p30 (its cap) | 294 / 0 | 8.17 | 288 |

| No GPU (VM 159), 720p30 (its cap), 15 s | Frames | CPU s |
|---|---|---|
| with audio | 383 / 21 | 28 |
| without audio | 442 / 0 | 24.7 |

Read them with care:
- Weak graphics hold 1080p60 in every format, HDR included. Native 2160p60 HEVC is too much for the P400 and
  the AMD integrated graphics; H.264 at 2160p60 is fine on the P400 and not on the AMD.
- Generated pictures compress too well to show what the disk buffer saves; the next section does.

## 0.4.0 speed check (2026-12-03)

`naddle-doctor bench 20 --size 1920x1080 --fps 60`, RTX 3090, nothing else running, one run each. Earlier
numbers were automatic 1.1-1.6 CPU s and 173 MB; 3 channels 1.30 s and 185 MB; 8 channels 2.58 s and 242 MB;
2 channels `--voice` 2.05 s and 173 MB.

| Run | CPU s | Peak private MB | Frames / dropped |
|---|---|---|---|
| automatic (2 channels) | 1.97 | 169 | 1161 / 0 |
| `--channels 3` | 1.53 | 185 | 1163 / 0 |
| `--channels 8` | 2.38 | 242 | 1163 / 0 |
| `--voice --channels 2` | 1.42 | 173 | 1163 / 0 |

No result is more than 30% worse than the earlier numbers. The automatic run is at the top of its earlier
range (1.97 against 1.6, a 23% rise); one run, so treat it as noise until repeated.

## A real game (2026-12-03)

Half-Life 2 at 3840x2160 on the RTX 3090 with Windows HDR on (so the tone mapping runs), recording 4K60 H.264 at
30 Mbps. The frame rate is the game's own `timedemo` of the same 1903 frames, with and without Naddle in turn.

| Setting | Without Naddle | With Naddle | Cost |
|---|---|---|---|
| default quality (8 and 6 runs) | 442.0 fps | 438.3 fps | 0.8% |
| 16x filtering (8x antialiasing asked for, the game saved 4x), GPU at 74-99% (12 and 20 runs) | 422.4 fps | 412.3 fps | 2.4% |

| Replay | Private memory |
|---|---|
| 60 s in memory | 323 MB at the start, level at 543 MB once full |
| 600 s setting, on disk, five minutes | 313 to 322 MB |

Processor: 5 to 8% of one core, and about 10% while also writing a session with HEVC. Saving 191 s (729 MB) from
disk took 1.6 s and peaked at 345 MB. Not measured: other games, and weak PCs with a game running.
