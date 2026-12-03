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
