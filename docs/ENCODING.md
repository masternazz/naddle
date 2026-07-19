# Media Foundation encoder diagnostic

Naddle's first encoder lane discovers Windows Media Foundation video encoder transforms, ties each
hardware transform to the DXGI adapter that exposed it, validates an exact NV12 configuration, and
selects a deterministic candidate. The diagnostic does not infer GPU ownership from a friendly name.

## Discovery flow

For the requested codec, `discover_media_foundation_encoders`:

1. Validates the dimensions, rational frame rate, bitrate/quality, codec, and rate-control mode.
2. Enumerates DXGI adapters and records each adapter's vendor ID and locally unique identifier (LUID).
3. Calls `MFTEnum2` once per physical adapter with `MFT_ENUM_ADAPTER_LUID`,
   `MFT_ENUM_FLAG_HARDWARE`, an NV12 input filter, and the requested codec output filter.
4. Activates every unique transform returned for that adapter.
5. Creates a D3D11 video device and Media Foundation DXGI device manager on the same adapter, then
   attaches it to the transform. This is required by some hardware MFTs even when the immediate probe
   uses only media types.
6. Applies the requested rate-control, bitrate or quality, and optional low-latency properties through
   `ICodecAPI`.
7. Sets the encoded output media type followed by the NV12 input media type at the requested
   resolution and frame rate.

The resulting `EncoderCandidate` retains the transform CLSID, hardware/software classification,
adapter identity, enumeration rank, and either an accepted flag or the exact stage/HRESULT that
failed. Duplicate registrations of one CLSID on one adapter are collapsed.

When `require_hardware` is false, discovery additionally enumerates synchronous and asynchronous
software MFTs without an adapter filter. Hardware candidates still rank ahead of software candidates.

Microsoft documents adapter-specific enumeration and the `MFT_ENUM_ADAPTER_LUID` filter in the
[`MFTEnum2` reference](https://learn.microsoft.com/windows/win32/api/mfapi/nf-mfapi-mftenum2).
The output-before-input type order and NV12 support follow the
[`H.264 encoder` contract](https://learn.microsoft.com/windows/win32/medfound/h-264-video-encoder).

## Settings contract

`EncoderSettings` currently models:

- H.264, HEVC, or AV1 output;
- even NV12 width and height, each no greater than 16384;
- a positive rational frame rate no greater than 1000 FPS;
- a Media Foundation-compatible 32-bit bitrate;
- constant bitrate, unconstrained variable bitrate, or quality rate control;
- quality from 1 through 100;
- optional low-latency mode.

The upper dimension/FPS bounds protect allocation calculations and diagnostics; they are not a claim
that every GPU supports those limits. Passing structural validation only permits hardware probing.
The selected MFT must still accept the exact media types and codec properties.

## Selection behavior

`select_encoder` is a pure function. It filters candidates in this order:

1. requested codec;
2. required adapter LUID and/or vendor ID;
3. hardware requirement;
4. acceptance of the requested configuration.

It chooses hardware before software, then respects Media Foundation's sorted enumeration order.
Every rejected candidate retains a human-readable reason. Failure results distinguish:

- invalid application settings;
- codec not installed/exposed;
- adapter or vendor mismatch;
- software-only availability when hardware is mandatory;
- exact settings rejected by every matching transform;
- COM, Media Foundation, DXGI, or MFT enumeration failure.

Each failure includes a suggested user action. Raw HRESULT values remain in technical detail for logs
and driver-specific support work.

## Encoder doctor

After CMake integration, examples are:

```powershell
naddle-encode-doctor
naddle-encode-doctor --codec hevc --width 2560 --height 1440 --fps 120 --bitrate 30000000
naddle-encode-doctor --codec h264 --vendor nvidia --rate-control cbr
naddle-encode-doctor --adapter-luid 0x17344 --no-low-latency
naddle-encode-doctor --allow-software
```

The report lists adapters, candidate/adapter associations, transform CLSIDs, per-candidate
configuration results, warnings, and the final selection. It exits with zero only when a candidate
accepts the request. Invalid command-line/settings input returns 2; discovery or selection failure
returns 1.

Adapter LUIDs are local identifiers and can change after a reboot, driver update, or device topology
change. Persist a stable product preference such as vendor/adapter policy, then resolve a current
LUID during startup rather than treating the numeric LUID as permanent identity.

## Probe boundary and next step

This diagnostic proves that the selected transform can activate on the chosen adapter, attach to a
D3D11 device manager, accept the requested codec controls, and accept matching output/NV12 input
types. It does **not** submit a synthetic frame or claim that a sustained encode will meet real-time
performance.

Hardware Media Foundation encoders are asynchronous. A correct frame-level test needs the production
DXGI surface allocator, `IMFMediaEventGenerator` event pump, stream-change/output handling, drain
protocol, and timeout/cancellation behavior. Adding a CPU-buffer shortcut here would produce false
failures for MFTs that require GPU-backed samples. The synthetic-frame diagnostic should therefore be
implemented with the encoder session/texture pipeline rather than this discovery component.

Runtime integration should retain the selected adapter, activation identity, and settings; create the
real D3D11 texture pool on that adapter; activate the MFT; set the same properties/types; submit a
small frame sequence; drain; and verify at least one non-empty encoded sample before recording begins.

## Build integration

Add these sources to `naddle_engine`:

```cmake
src/encoding_selection.cpp
src/encoding_mf_windows.cpp
```

The engine also needs `d3d11` in addition to its existing `dxgi`, `mf`, `mfplat`, `mfuuid`, and
`ole32` Windows libraries.

Add `apps/encode-doctor` from the root CMake file. For tests, build
`tests/encoding_selection_tests.cpp`, link it to `Naddle::Engine`, apply `naddle_set_warnings`, and
register it with CTest. The pure selection tests perform no device discovery and are deterministic.
