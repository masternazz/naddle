# Hardware H.264 sample proof

Naddle's sample encoder is a Windows-only proof that exercises the complete GPU-to-H.264 path. It
does not fall back to a software encoder. The reusable entry point is
`naddle::encoding::encode_hardware_h264_sample` in
`<naddle/encoding/hardware_h264_sample.hpp>`.

The proof performs the following bounded operation:

1. Enumerates physical DXGI adapters, optionally restricted to one LUID.
2. Uses `MFTEnum2` with `MFT_ENUM_FLAG_HARDWARE` and the adapter's
   `MFT_ENUM_ADAPTER_LUID` value. Software MFTs are never enumerated.
3. Creates a D3D11 video device on that same adapter and gives its DXGI device manager to the MFT.
4. Negotiates NV12 input and H.264 output, then submits generated GPU-backed NV12 surfaces.
5. Services `METransformNeedInput` and `METransformHaveOutput`, handles output stream changes, sends
   end-of-stream plus drain, and waits for `METransformDrainComplete` with a caller-selected timeout.
6. Converts both length-prefixed H.264 samples and AVC configuration records to Annex-B.
7. Requires a non-empty stream containing SPS, PPS, and at least one VCL NAL before writing it.

The event protocol follows Microsoft's [asynchronous MFT
contract](https://learn.microsoft.com/en-us/windows/win32/medfound/asynchronous-mfts) and [drain
contract](https://learn.microsoft.com/en-us/windows/win32/medfound/mft-message-command-drain). Input
samples wrap D3D11 NV12 textures with
[`MFCreateDXGISurfaceBuffer`](https://learn.microsoft.com/en-us/windows/win32/api/mfapi/nf-mfapi-mfcreatedxgisurfacebuffer).

## Result model

`HardwareH264SampleResult` reports the selected adapter and encoder, submitted and returned sample
counts, byte count, elementary-stream inspection, and one explicit status:

- `succeeded`: hardware encoding, validation, and file write completed.
- `hardware_unavailable`: no physical adapter or adapter-matched hardware H.264 MFT was available.
- `unsupported_configuration`: hardware was found but rejected activation, DXGI, or media types.
- `timed_out`: the asynchronous MFT did not produce the next event or finish draining in time.
- `encode_failed`, `output_validation_failed`, or `file_write_failed`: a later stage failed with a
  detail string. `invalid_options` is returned before device work.

The function refuses to overwrite an existing output path. It writes only after validating all
encoded data in memory and removes a partially written file if the write fails.

## Doctor

`naddle-encode-sample-doctor` encodes 30 synthetic 320x180 NV12 frames at 30 FPS and 2 Mbit/s. It
writes a unique `.h264` file under the process temporary directory, verifies that the saved file is
non-empty and valid Annex-B, deletes it, and verifies deletion.

Exit codes are:

- `0`: hardware H.264 is supported and the live proof passed.
- `1`: hardware was found, but configuration, encoding, validation, writing, or cleanup failed.
- `2`: hardware H.264 is unavailable. This is a precise unsupported result, not software fallback.

## Build integration

Add these Windows sources to `naddle_engine`:

```cmake
engine/src/encoding_h264_annexb.cpp
engine/src/encoding_h264_sample_windows.cpp
```

The Windows target needs `d3d11`, `dxgi`, `mf`, `mfplat`, `mfuuid`, and `ole32`. Add
`apps/encode-sample-doctor` as a subdirectory, and build `tests/encoding_h264_annexb_tests.cpp` with
`encoding_h264_annexb.cpp` for the deterministic parser/validation suite.
