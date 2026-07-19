#include <cstdlib>
#include <iostream>
#include <limits>
#include <naddle/encoding/encoder_diagnostic.hpp>
#include <string>
#include <vector>

namespace {

using naddle::encoding::AdapterIdentity;
using naddle::encoding::EncoderCandidate;
using naddle::encoding::EncoderErrorCode;
using naddle::encoding::EncoderRequest;
using naddle::encoding::EncoderSettings;
using naddle::encoding::RateControl;
using naddle::encoding::VideoCodec;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string& message) {
  expect(actual == expected, message);
}

[[nodiscard]] AdapterIdentity adapter(std::string name, const std::uint32_t vendor,
                                      const std::uint64_t luid) {
  return {
      .name = std::move(name),
      .vendor_id = vendor,
      .luid = luid,
      .software = false,
  };
}

[[nodiscard]] EncoderCandidate candidate(std::string name, const VideoCodec codec,
                                         const bool hardware, const std::uint32_t rank,
                                         const bool accepts = true,
                                         std::optional<AdapterIdentity> gpu = std::nullopt,
                                         std::string error = {}) {
  return {
      .name = std::move(name),
      .codec = codec,
      .hardware = hardware,
      .adapter = std::move(gpu),
      .accepts_configuration = accepts,
      .configuration_error = std::move(error),
      .enumeration_rank = rank,
  };
}

void expect_validation_error(EncoderSettings settings, const EncoderErrorCode expected,
                             const std::string& message) {
  const auto error = naddle::encoding::validate_settings(settings);
  expect_equal(error.code, expected, message);
  expect(!error.summary.empty(), message + " has a summary");
  expect(!error.action.empty(), message + " has an action");
}

void test_settings_validation() {
  expect_equal(naddle::encoding::validate_settings({}).code, EncoderErrorCode::None,
               "default settings are valid");

  EncoderSettings settings;
  settings.codec = static_cast<VideoCodec>(99);
  expect_validation_error(settings, EncoderErrorCode::InvalidCodec, "invalid codec");

  settings = {};
  settings.width = 0;
  expect_validation_error(settings, EncoderErrorCode::InvalidDimensions, "zero width");
  settings.width = 16'386;
  expect_validation_error(settings, EncoderErrorCode::InvalidDimensions, "oversized width");

  settings = {};
  settings.height = 1'079;
  expect_validation_error(settings, EncoderErrorCode::Nv12RequiresEvenDimensions,
                          "odd NV12 height");

  settings = {};
  settings.frame_rate_numerator = 0;
  expect_validation_error(settings, EncoderErrorCode::InvalidFrameRate, "zero frame rate");
  settings.frame_rate_numerator = 1001;
  settings.frame_rate_denominator = 1;
  expect_validation_error(settings, EncoderErrorCode::InvalidFrameRate, "excessive frame rate");
  settings.frame_rate_numerator = 60'000;
  settings.frame_rate_denominator = 1'001;
  expect_equal(naddle::encoding::validate_settings(settings).code, EncoderErrorCode::None,
               "rational NTSC-like frame rate is valid");

  settings = {};
  settings.bitrate = 0;
  expect_validation_error(settings, EncoderErrorCode::InvalidBitrate, "zero bitrate");
  settings.bitrate = static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) + 1;
  expect_validation_error(settings, EncoderErrorCode::InvalidBitrate, "oversized bitrate");

  settings = {};
  settings.rate_control = RateControl::Quality;
  settings.quality = 0;
  expect_validation_error(settings, EncoderErrorCode::InvalidQuality, "zero quality");
  settings.quality = 101;
  expect_validation_error(settings, EncoderErrorCode::InvalidQuality, "oversized quality");

  settings = {};
  settings.rate_control = static_cast<RateControl>(99);
  expect_validation_error(settings, EncoderErrorCode::InvalidRateControl, "invalid rate control");
}

void test_hardware_and_rank_selection() {
  const AdapterIdentity nvidia = adapter("GPU A", 0x10DE, 10);
  const std::vector candidates = {
      candidate("software", VideoCodec::H264, false, 0),
      candidate("hardware later", VideoCodec::H264, true, 5, true, nvidia),
      candidate("hardware first", VideoCodec::H264, true, 2, true, nvidia),
  };

  EncoderRequest request;
  request.require_hardware = false;
  const auto result = naddle::encoding::select_encoder(request, candidates);
  expect(result.selected.has_value(), "selection finds an accepted candidate");
  expect_equal(result.selected->name, std::string("hardware first"),
               "hardware wins over software, then enumeration rank breaks ties");
}

void test_codec_unavailable() {
  const std::vector candidates = {
      candidate("H.264 only", VideoCodec::H264, true, 0, true, adapter("GPU", 0x8086, 1)),
  };
  EncoderRequest request;
  request.settings.codec = VideoCodec::Av1;
  const auto result = naddle::encoding::select_encoder(request, candidates);
  expect(!result.selected.has_value(), "missing codec does not select");
  expect_equal(result.error.code, EncoderErrorCode::CodecUnavailable,
               "missing codec has a specific error");
  expect(!result.error.action.empty(), "missing codec error is actionable");
}

void test_adapter_and_vendor_constraints() {
  const std::vector candidates = {
      candidate("NVIDIA", VideoCodec::H264, true, 0, true, adapter("GPU A", 0x10DE, 10)),
      candidate("Intel", VideoCodec::H264, true, 1, true, adapter("GPU B", 0x8086, 20)),
  };

  EncoderRequest request;
  request.required_vendor_id = 0x8086;
  auto result = naddle::encoding::select_encoder(request, candidates);
  expect(result.selected.has_value(), "vendor filter finds matching GPU");
  expect_equal(result.selected->name, std::string("Intel"), "vendor filter selects Intel");

  request.required_adapter_luid = 10;
  result = naddle::encoding::select_encoder(request, candidates);
  expect(!result.selected.has_value(), "conflicting vendor and LUID do not select");
  expect_equal(result.error.code, EncoderErrorCode::AdapterUnavailable,
               "conflicting adapter filters report adapter unavailable");

  request.required_vendor_id.reset();
  result = naddle::encoding::select_encoder(request, candidates);
  expect_equal(result.selected->name, std::string("NVIDIA"), "exact LUID selects exact adapter");
}

void test_hardware_requirement_and_software_fallback() {
  const std::vector candidates = {
      candidate("software", VideoCodec::H264, false, 0),
  };
  EncoderRequest request;
  auto result = naddle::encoding::select_encoder(request, candidates);
  expect_equal(result.error.code, EncoderErrorCode::HardwareUnavailable,
               "software-only candidates report hardware unavailable");

  request.require_hardware = false;
  result = naddle::encoding::select_encoder(request, candidates);
  expect(result.selected.has_value(), "software can be explicitly allowed");
  expect_equal(result.selected->name, std::string("software"), "software fallback selected");
}

void test_unsupported_settings_are_actionable() {
  const std::vector candidates = {
      candidate("GPU encoder", VideoCodec::Hevc, true, 0, false, adapter("GPU", 0x1002, 30),
                "The encoder rejected NV12 input at these settings: HRESULT 0xC00D36B4"),
  };
  EncoderRequest request;
  request.settings.codec = VideoCodec::Hevc;
  const auto result = naddle::encoding::select_encoder(request, candidates);
  expect_equal(result.error.code, EncoderErrorCode::SettingsUnsupported,
               "configuration rejection has a specific error");
  expect(result.error.technical_detail.find("HRESULT") != std::string::npos,
         "configuration rejection preserves technical detail");
  expect(!result.error.action.empty(), "configuration rejection recommends corrective action");
  expect_equal(result.rejections.size(), std::size_t{1}, "candidate rejection is retained");
}

void test_invalid_request_stops_selection() {
  EncoderRequest request;
  request.settings.width = 1;
  const std::vector candidates = {
      candidate("would work", VideoCodec::H264, true, 0, true, adapter("GPU", 0x10DE, 1)),
  };
  const auto result = naddle::encoding::select_encoder(request, candidates);
  expect_equal(result.error.code, EncoderErrorCode::Nv12RequiresEvenDimensions,
               "selection validates before inspecting candidates");
  expect(result.rejections.empty(), "invalid request does not create misleading rejections");
}

void test_names() {
  expect_equal(naddle::encoding::to_string(VideoCodec::H264), std::string_view("H.264"),
               "H.264 display name");
  expect_equal(naddle::encoding::to_string(VideoCodec::Hevc), std::string_view("HEVC"),
               "HEVC display name");
  expect_equal(naddle::encoding::to_string(VideoCodec::Av1), std::string_view("AV1"),
               "AV1 display name");
  expect_equal(naddle::encoding::vendor_name(0x10DE), std::string("NVIDIA"), "NVIDIA vendor name");
  expect(naddle::encoding::vendor_name(0x1234).find("0x1234") != std::string::npos,
         "unknown vendor retains its numeric ID");
}

}  // namespace

int main() {
  test_settings_validation();
  test_hardware_and_rank_selection();
  test_codec_unavailable();
  test_adapter_and_vendor_constraints();
  test_hardware_requirement_and_software_fallback();
  test_unsupported_settings_are_actionable();
  test_invalid_request_stops_selection();
  test_names();

  if (failures == 0) {
    std::cout << "All Naddle encoder-selection tests passed.\n";
    return EXIT_SUCCESS;
  }

  std::cerr << failures << " encoder-selection test(s) failed.\n";
  return EXIT_FAILURE;
}
