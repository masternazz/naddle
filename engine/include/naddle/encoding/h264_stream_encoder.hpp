#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <wrl/client.h>

namespace naddle::encoding {

enum class StreamEncoderState : std::uint8_t {
  Stopped,
  Running,
  Drained,
  Failed,
};

enum class StreamEncoderPreference : std::uint8_t {
  // Try adapter-matched hardware encoders first and fall back to a software MFT automatically.
  PreferHardware,
  // Fail start() when no hardware encoder accepts the session.
  RequireHardware,
  // Skip hardware enumeration entirely and use a synchronous software MFT.
  RequireSoftware,
};

struct H264StreamEncoderOptions {
  // Output dimensions. Must be even; BGRA input frames are scaled/converted to this size.
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t frames_per_second{60};
  std::uint32_t bitrate{12'000'000};
  // Maximum frames between keyframes. Zero leaves the encoder's default GOP. Set this to bound
  // keyframe spacing, for example to cut short replay segments on keyframe boundaries.
  std::uint32_t keyframe_interval{0};
  bool low_latency{true};
  // The device that owns submitted BGRA textures. The encoder MFT and the BGRA-to-NV12 video
  // processor both run on this device; it must have been created with video support.
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  std::chrono::milliseconds event_timeout{10'000};
  StreamEncoderPreference preference{StreamEncoderPreference::PreferHardware};
};

// One complete Annex-B access unit. The first unit is always a keyframe carrying SPS/PPS and is
// rebased to timestamp zero, matching the Matroska muxer's decodable-start requirement.
struct EncodedVideoAccessUnit {
  std::chrono::nanoseconds timestamp{};
  std::chrono::nanoseconds duration{};
  bool keyframe{};
  std::vector<std::byte> annex_b;
};

struct StreamEncoderStats {
  StreamEncoderState state{StreamEncoderState::Stopped};
  std::uint64_t submitted_frames{};
  std::uint64_t output_access_units{};
  std::uint64_t encoded_bytes{};
  // True once start() succeeds on a hardware encoder; false for the software fallback.
  bool hardware{};
  std::string encoder_name;
  std::string adapter_name;
};

[[nodiscard]] std::string validate_h264_stream_encoder_options(
    const H264StreamEncoderOptions& options);
[[nodiscard]] std::string_view to_string(StreamEncoderState state) noexcept;
[[nodiscard]] std::string_view to_string(StreamEncoderPreference preference) noexcept;

// Packs a mapped NV12 staging texture into tightly packed NV12 planes. The mapped memory holds
// height luma rows followed by height / 2 interleaved chroma rows, each padded to row_pitch bytes,
// with the chroma plane starting at row_pitch * height. The packed destination must hold exactly
// width * height * 3 / 2 bytes. Returns false when dimensions or span sizes are inconsistent.
[[nodiscard]] bool pack_nv12_planes(std::span<const std::byte> mapped, std::size_t row_pitch,
                                    std::uint32_t width, std::uint32_t height,
                                    std::span<std::byte> packed) noexcept;

// Streaming session over an adapter-matched asynchronous hardware H.264 MFT, with an automatic
// fallback to a synchronous software MFT when no hardware encoder accepts the session. Frames are
// converted BGRA to NV12 on the caller's device; the software path additionally reads the NV12
// frame back through a staging texture into system memory. Both paths produce identical output
// semantics: Annex-B access units, a keyframe carrying SPS/PPS first, timestamps rebased so the
// first submitted frame encodes at zero. Not thread-safe; drive it from a single thread.
class H264StreamEncoder final {
 public:
  explicit H264StreamEncoder(H264StreamEncoderOptions options);
  ~H264StreamEncoder();

  H264StreamEncoder(const H264StreamEncoder&) = delete;
  H264StreamEncoder& operator=(const H264StreamEncoder&) = delete;
  H264StreamEncoder(H264StreamEncoder&&) = delete;
  H264StreamEncoder& operator=(H264StreamEncoder&&) = delete;

  [[nodiscard]] bool start();
  // Converts and submits one BGRA frame stamped with a monotonic capture timestamp. Encoded output
  // becomes available through take_output as the asynchronous transform produces it.
  [[nodiscard]] bool encode(ID3D11Texture2D& bgra_texture,
                            std::chrono::nanoseconds capture_timestamp);
  // Flushes the transform and collects every remaining access unit. The session cannot encode
  // after draining.
  [[nodiscard]] bool drain();
  void stop() noexcept;

  [[nodiscard]] std::vector<EncodedVideoAccessUnit> take_output();
  [[nodiscard]] StreamEncoderStats stats() const;
  [[nodiscard]] std::string last_error() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::encoding
