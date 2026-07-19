#include <algorithm>
#include <limits>
#include <naddle/encoding/encoder_diagnostic.hpp>
#include <sstream>
#include <utility>

namespace naddle::encoding {
namespace {

[[nodiscard]] EncoderError make_error(const EncoderErrorCode code, std::string summary,
                                      std::string action, std::string detail = {}) {
  return {
      .code = code,
      .summary = std::move(summary),
      .action = std::move(action),
      .technical_detail = std::move(detail),
  };
}

[[nodiscard]] bool valid_codec(const VideoCodec codec) noexcept {
  switch (codec) {
    case VideoCodec::H264:
    case VideoCodec::Hevc:
    case VideoCodec::Av1:
      return true;
  }
  return false;
}

[[nodiscard]] bool valid_rate_control(const RateControl mode) noexcept {
  switch (mode) {
    case RateControl::ConstantBitrate:
    case RateControl::VariableBitrate:
    case RateControl::Quality:
      return true;
  }
  return false;
}

[[nodiscard]] bool candidate_matches_adapter(const EncoderRequest& request,
                                             const EncoderCandidate& candidate) noexcept {
  if (request.required_adapter_luid.has_value() &&
      (!candidate.adapter.has_value() ||
       candidate.adapter->luid != *request.required_adapter_luid)) {
    return false;
  }
  if (request.required_vendor_id.has_value() &&
      (!candidate.adapter.has_value() ||
       candidate.adapter->vendor_id != *request.required_vendor_id)) {
    return false;
  }
  return true;
}

}  // namespace

std::string_view to_string(const VideoCodec codec) noexcept {
  switch (codec) {
    case VideoCodec::H264:
      return "H.264";
    case VideoCodec::Hevc:
      return "HEVC";
    case VideoCodec::Av1:
      return "AV1";
  }
  return "unknown";
}

std::string_view to_string(const RateControl mode) noexcept {
  switch (mode) {
    case RateControl::ConstantBitrate:
      return "constant bitrate";
    case RateControl::VariableBitrate:
      return "variable bitrate";
    case RateControl::Quality:
      return "quality";
  }
  return "unknown";
}

std::string_view to_string(const EncoderErrorCode code) noexcept {
  switch (code) {
    case EncoderErrorCode::None:
      return "none";
    case EncoderErrorCode::InvalidCodec:
      return "invalid_codec";
    case EncoderErrorCode::InvalidDimensions:
      return "invalid_dimensions";
    case EncoderErrorCode::Nv12RequiresEvenDimensions:
      return "nv12_requires_even_dimensions";
    case EncoderErrorCode::InvalidFrameRate:
      return "invalid_frame_rate";
    case EncoderErrorCode::InvalidBitrate:
      return "invalid_bitrate";
    case EncoderErrorCode::InvalidQuality:
      return "invalid_quality";
    case EncoderErrorCode::InvalidRateControl:
      return "invalid_rate_control";
    case EncoderErrorCode::PlatformInitializationFailed:
      return "platform_initialization_failed";
    case EncoderErrorCode::EnumerationFailed:
      return "enumeration_failed";
    case EncoderErrorCode::CodecUnavailable:
      return "codec_unavailable";
    case EncoderErrorCode::AdapterUnavailable:
      return "adapter_unavailable";
    case EncoderErrorCode::HardwareUnavailable:
      return "hardware_unavailable";
    case EncoderErrorCode::SettingsUnsupported:
      return "settings_unsupported";
  }
  return "unknown";
}

std::string vendor_name(const std::uint32_t vendor_id) {
  switch (vendor_id) {
    case 0x10DE:
      return "NVIDIA";
    case 0x1002:
    case 0x1022:
      return "AMD";
    case 0x8086:
      return "Intel";
    case 0x1414:
      return "Microsoft";
    default: {
      std::ostringstream output;
      output << "vendor 0x" << std::hex << vendor_id;
      return output.str();
    }
  }
}

EncoderError validate_settings(const EncoderSettings& settings) {
  if (!valid_codec(settings.codec)) {
    return make_error(EncoderErrorCode::InvalidCodec, "The requested codec is not recognized.",
                      "Choose H.264, HEVC, or AV1.");
  }
  if (settings.width == 0 || settings.height == 0 || settings.width > 16'384 ||
      settings.height > 16'384) {
    return make_error(EncoderErrorCode::InvalidDimensions,
                      "The requested frame dimensions are outside Naddle's safe range.",
                      "Choose a width and height between 1 and 16384 pixels.");
  }
  if ((settings.width % 2) != 0 || (settings.height % 2) != 0) {
    return make_error(EncoderErrorCode::Nv12RequiresEvenDimensions,
                      "NV12 input requires an even width and height.",
                      "Round both dimensions to even numbers, such as 1920x1080.");
  }
  if (settings.frame_rate_numerator == 0 || settings.frame_rate_denominator == 0 ||
      static_cast<std::uint64_t>(settings.frame_rate_numerator) >
          static_cast<std::uint64_t>(settings.frame_rate_denominator) * 1'000ULL) {
    return make_error(EncoderErrorCode::InvalidFrameRate,
                      "The requested frame rate is zero or above 1000 FPS.",
                      "Use a positive rational frame rate no greater than 1000 FPS.");
  }
  if (!valid_rate_control(settings.rate_control)) {
    return make_error(EncoderErrorCode::InvalidRateControl,
                      "The requested rate-control mode is not recognized.",
                      "Choose constant bitrate, variable bitrate, or quality mode.");
  }
  if (settings.bitrate == 0 || settings.bitrate > std::numeric_limits<std::uint32_t>::max()) {
    return make_error(EncoderErrorCode::InvalidBitrate,
                      "The bitrate cannot be represented by Media Foundation.",
                      "Choose a bitrate from 1 through 4,294,967,295 bits per second.");
  }
  if (settings.rate_control == RateControl::Quality &&
      (settings.quality == 0 || settings.quality > 100)) {
    return make_error(EncoderErrorCode::InvalidQuality,
                      "Quality mode requires a quality value from 1 through 100.",
                      "Choose a quality value in the inclusive range 1-100.");
  }
  return {};
}

EncoderSelection select_encoder(const EncoderRequest& request,
                                const std::span<const EncoderCandidate> candidates) {
  EncoderSelection result;
  result.error = validate_settings(request.settings);
  if (result.error.code != EncoderErrorCode::None) {
    return result;
  }

  std::vector<const EncoderCandidate*> codec_matches;
  std::vector<const EncoderCandidate*> adapter_matches;
  std::vector<const EncoderCandidate*> hardware_matches;
  std::vector<const EncoderCandidate*> supported;

  for (const auto& candidate : candidates) {
    if (candidate.codec != request.settings.codec) {
      result.rejections.push_back({.candidate_name = candidate.name, .reason = "different codec"});
      continue;
    }
    codec_matches.push_back(&candidate);

    if (!candidate_matches_adapter(request, candidate)) {
      result.rejections.push_back(
          {.candidate_name = candidate.name, .reason = "different adapter or GPU vendor"});
      continue;
    }
    adapter_matches.push_back(&candidate);

    if (request.require_hardware && !candidate.hardware) {
      result.rejections.push_back({.candidate_name = candidate.name,
                                   .reason = "software encoder while hardware is required"});
      continue;
    }
    hardware_matches.push_back(&candidate);

    if (!candidate.accepts_configuration) {
      result.rejections.push_back({.candidate_name = candidate.name,
                                   .reason = candidate.configuration_error.empty()
                                                 ? "encoder rejected the requested settings"
                                                 : candidate.configuration_error});
      continue;
    }
    supported.push_back(&candidate);
  }

  if (codec_matches.empty()) {
    result.error = make_error(
        EncoderErrorCode::CodecUnavailable,
        std::string("No Media Foundation ") + std::string(to_string(request.settings.codec)) +
            " encoder was found.",
        "Choose H.264, install the latest GPU driver, or install the codec component required by "
        "Windows.");
    return result;
  }
  if (adapter_matches.empty()) {
    result.error = make_error(
        EncoderErrorCode::AdapterUnavailable,
        "No encoder matched the requested graphics adapter or GPU vendor.",
        "Run the encoder doctor without an adapter filter, or select a LUID/vendor shown in its "
        "adapter list.");
    return result;
  }
  if (hardware_matches.empty()) {
    result.error = make_error(
        EncoderErrorCode::HardwareUnavailable,
        "The requested codec is available only through a software encoder for this selection.",
        "Allow software fallback, choose H.264, or update the selected GPU's driver.");
    return result;
  }
  if (supported.empty()) {
    result.error = make_error(
        EncoderErrorCode::SettingsUnsupported,
        "Every matching encoder rejected the requested video configuration.",
        "Lower the resolution, frame rate, or bitrate; disable low latency; or choose another "
        "codec/adapter.",
        result.rejections.empty() ? std::string{} : result.rejections.back().reason);
    return result;
  }

  std::ranges::stable_sort(supported, [](const auto* left, const auto* right) {
    if (left->hardware != right->hardware) {
      return left->hardware;
    }
    return left->enumeration_rank < right->enumeration_rank;
  });
  result.selected = *supported.front();
  return result;
}

}  // namespace naddle::encoding
