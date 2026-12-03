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
