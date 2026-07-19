#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <d3d11.h>
#include <memory>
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

struct H264StreamEncoderOptions {
  // Output dimensions. Must be even; BGRA input frames are scaled/converted to this size.
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t frames_per_second{60};
  std::uint32_t bitrate{12'000'000};
  bool low_latency{true};
  // The device that owns submitted BGRA textures. The encoder MFT and the BGRA-to-NV12 video
  // processor both run on this device; it must have been created with video support.
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  std::chrono::milliseconds event_timeout{10'000};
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
  std::string encoder_name;
  std::string adapter_name;
};

[[nodiscard]] std::string validate_h264_stream_encoder_options(
    const H264StreamEncoderOptions& options);
[[nodiscard]] std::string_view to_string(StreamEncoderState state) noexcept;

// Streaming session over an adapter-matched asynchronous hardware H.264 MFT. Frames are converted
// BGRA to NV12 on the caller's device without CPU readback. Timestamps are rebased so the first
// submitted frame encodes at zero. Not thread-safe; drive it from a single thread.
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
