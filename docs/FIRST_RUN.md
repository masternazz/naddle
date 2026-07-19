# First-run recommendation

`naddle-first-run-doctor` converts the existing read-only GPU, hardware encoder,
audio endpoint, display, and storage scan into a conservative initial profile.
It does not capture or retain media.

The recommendation is intentionally a starting point, not a product limit.
Naddle's shared settings model continues to accept validated custom resolutions,
frame rates, bitrates, codecs, audio tracks, and replay durations. First run must
never claim that an arbitrary combination is sustainable merely because the
individual values are syntactically valid.

Current starting ceilings are 1440p60 on adapters with at least 6 GiB dedicated
video memory, 1080p60 with at least 2 GiB, and 720p30 otherwise. The source aspect
ratio is retained when it is scaled down. H.264 is selected for compatibility,
HDR is disabled, and an explicit hardware H.264 transform is required before the
profile is marked ready.

Microphone capture starts enabled only when an active input exists. Voice chat,
music, and remaining-system isolation require a later explicit process choice.
The storage recommendation preserves a 2 GiB reserve and refuses to mark setup
ready when the longest default replay cannot fit.
