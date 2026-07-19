#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::encoding {

enum class VideoCodec {
  H264,
  Hevc,
  Av1,
};

enum class RateControl {
  ConstantBitrate,
  VariableBitrate,
  Quality,
};

struct EncoderSettings {
  VideoCodec codec{VideoCodec::H264};
  std::uint32_t width{1920};
  std::uint32_t height{1080};
  std::uint32_t frame_rate_numerator{60};
  std::uint32_t frame_rate_denominator{1};
  std::uint64_t bitrate{12'000'000};
  RateControl rate_control{RateControl::VariableBitrate};
  std::uint32_t quality{70};
  bool low_latency{true};
};

struct AdapterIdentity {
  std::string name;
  std::uint32_t vendor_id{};
  std::uint64_t luid{};
  bool software{};
};

struct EncoderRequest {
  EncoderSettings settings;
  std::optional<std::uint64_t> required_adapter_luid;
  std::optional<std::uint32_t> required_vendor_id;
  bool require_hardware{true};
};

struct EncoderCandidate {
  std::string name;
  std::string activation_id;
  std::string hardware_url;
  VideoCodec codec{VideoCodec::H264};
  bool hardware{};
  std::optional<AdapterIdentity> adapter;
  bool accepts_configuration{};
  std::string configuration_error;
  std::uint32_t enumeration_rank{};
};

enum class EncoderErrorCode {
  None,
  InvalidCodec,
  InvalidDimensions,
  Nv12RequiresEvenDimensions,
  InvalidFrameRate,
  InvalidBitrate,
  InvalidQuality,
  InvalidRateControl,
  PlatformInitializationFailed,
  EnumerationFailed,
  CodecUnavailable,
  AdapterUnavailable,
  HardwareUnavailable,
  SettingsUnsupported,
};

struct EncoderError {
  EncoderErrorCode code{EncoderErrorCode::None};
  std::string summary;
  std::string action;
  std::string technical_detail;
};

struct CandidateRejection {
  std::string candidate_name;
  std::string reason;
};

struct EncoderSelection {
  std::optional<EncoderCandidate> selected;
  EncoderError error;
  std::vector<CandidateRejection> rejections;
};

struct EncoderDiscovery {
  std::vector<AdapterIdentity> adapters;
  std::vector<EncoderCandidate> candidates;
  std::vector<std::string> warnings;
  EncoderError error;
};

[[nodiscard]] std::string_view to_string(VideoCodec codec) noexcept;
[[nodiscard]] std::string_view to_string(RateControl mode) noexcept;
[[nodiscard]] std::string_view to_string(EncoderErrorCode code) noexcept;
[[nodiscard]] std::string vendor_name(std::uint32_t vendor_id);

// Pure validation and selection helpers. They do not initialize COM or Media Foundation.
[[nodiscard]] EncoderError validate_settings(const EncoderSettings& settings);
[[nodiscard]] EncoderSelection select_encoder(const EncoderRequest& request,
                                              std::span<const EncoderCandidate> candidates);

// Enumerates Media Foundation MFTs, filtered per DXGI adapter LUID, and asks every activation to
// accept the requested output and NV12 input media types. No media frames are submitted.
[[nodiscard]] EncoderDiscovery discover_media_foundation_encoders(const EncoderRequest& request);

}  // namespace naddle::encoding
