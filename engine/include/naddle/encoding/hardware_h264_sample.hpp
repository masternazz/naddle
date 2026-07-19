#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace naddle::encoding {

enum class HardwareSampleStatus {
  Succeeded,
  InvalidOptions,
  HardwareUnavailable,
  UnsupportedConfiguration,
  TimedOut,
  EncodeFailed,
  OutputValidationFailed,
  FileWriteFailed,
};

struct HardwareH264SampleOptions {
  std::uint32_t width{320};
  std::uint32_t height{180};
  std::uint32_t frames_per_second{30};
  std::uint32_t frame_count{30};
  std::uint32_t bitrate{2'000'000};
  bool low_latency{true};
  std::optional<std::uint64_t> adapter_luid;
  std::filesystem::path output_path;
  std::chrono::milliseconds event_timeout{10'000};
};

struct AnnexBInspection {
  bool valid{};
  std::size_t nal_unit_count{};
  std::size_t access_unit_count{};
  bool has_sequence_parameter_set{};
  bool has_picture_parameter_set{};
  bool has_idr_frame{};
  bool has_non_idr_frame{};
  std::string detail;
};

struct HardwareH264SampleResult {
  HardwareSampleStatus status{HardwareSampleStatus::EncodeFailed};
  std::string detail;
  std::string encoder_name;
  std::string adapter_name;
  std::uint64_t adapter_luid{};
  std::uint32_t submitted_frames{};
  std::uint32_t output_samples{};
  std::uint64_t encoded_bytes{};
  std::filesystem::path output_path;
  AnnexBInspection inspection;
};

[[nodiscard]] std::string validate_hardware_h264_sample_options(
    const HardwareH264SampleOptions& options);
[[nodiscard]] AnnexBInspection inspect_annex_b_h264(std::span<const std::byte> bytes);

// Converts a Media Foundation H.264 sample to Annex-B. The sample may already contain start codes
// or may use four-byte big-endian NAL lengths. Returns an empty optional for malformed data.
[[nodiscard]] std::optional<std::vector<std::byte>> normalize_h264_sample_to_annex_b(
    std::span<const std::byte> sample);

// Converts either Annex-B sequence data or an AVCDecoderConfigurationRecord into Annex-B SPS/PPS.
[[nodiscard]] std::optional<std::vector<std::byte>> normalize_h264_sequence_header_to_annex_b(
    std::span<const std::byte> sequence_header);

// Enumerates adapter-filtered hardware H.264 MFTs only, submits GPU-backed synthetic NV12 frames,
// drains the asynchronous transform, validates Annex-B output, and writes output_path on success.
[[nodiscard]] HardwareH264SampleResult encode_hardware_h264_sample(
    const HardwareH264SampleOptions& options);

[[nodiscard]] const char* to_string(HardwareSampleStatus status) noexcept;

}  // namespace naddle::encoding
