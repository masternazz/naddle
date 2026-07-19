#include <charconv>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <naddle/encoding/encoder_diagnostic.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace {

using naddle::encoding::EncoderError;
using naddle::encoding::EncoderErrorCode;
using naddle::encoding::EncoderRequest;
using naddle::encoding::RateControl;
using naddle::encoding::VideoCodec;

void print_help() {
  std::cout << "Naddle Media Foundation encoder diagnostic\n\n"
            << "Usage: naddle-encode-doctor [options]\n\n"
            << "  --codec h264|hevc|av1       Codec (default: h264)\n"
            << "  --width PIXELS              Even NV12 width (default: 1920)\n"
            << "  --height PIXELS             Even NV12 height (default: 1080)\n"
            << "  --fps N or N/D              Frame rate (default: 60)\n"
            << "  --bitrate BPS               Target bitrate (default: 12000000)\n"
            << "  --rate-control cbr|vbr|quality\n"
            << "  --quality 1-100             Quality value for quality mode\n"
            << "  --adapter-luid HEX          Require one DXGI adapter LUID\n"
            << "  --vendor nvidia|amd|intel|ID\n"
            << "  --allow-software            Include Media Foundation software MFTs\n"
            << "  --no-low-latency            Do not require low-latency codec mode\n"
            << "  --help                      Show this help\n";
}

[[nodiscard]] std::optional<std::uint64_t> parse_unsigned(const std::string_view text) {
  if (text.empty()) {
    return std::nullopt;
  }

  int base = 10;
  std::string_view digits = text;
  if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    base = 16;
    digits.remove_prefix(2);
  }
  if (digits.empty()) {
    return std::nullopt;
  }

  std::uint64_t value = 0;
  const auto [end, error] =
      std::from_chars(digits.data(), digits.data() + digits.size(), value, base);
  if (error != std::errc{} || end != digits.data() + digits.size()) {
    return std::nullopt;
  }
  return value;
}

[[nodiscard]] bool assign_uint32(const std::string_view text, std::uint32_t& output) {
  const auto parsed = parse_unsigned(text);
  if (!parsed.has_value() || *parsed > std::numeric_limits<std::uint32_t>::max()) {
    return false;
  }
  output = static_cast<std::uint32_t>(*parsed);
  return true;
}

[[nodiscard]] bool parse_frame_rate(const std::string_view text, std::uint32_t& numerator,
                                    std::uint32_t& denominator) {
  const auto separator = text.find('/');
  if (separator == std::string_view::npos) {
    denominator = 1;
    return assign_uint32(text, numerator);
  }
  return assign_uint32(text.substr(0, separator), numerator) &&
         assign_uint32(text.substr(separator + 1), denominator);
}

[[nodiscard]] std::optional<std::uint32_t> parse_vendor(const std::string_view text) {
  if (text == "nvidia") {
    return 0x10DE;
  }
  if (text == "amd") {
    return 0x1002;
  }
  if (text == "intel") {
    return 0x8086;
  }
  const auto parsed = parse_unsigned(text);
  if (!parsed.has_value() || *parsed > std::numeric_limits<std::uint32_t>::max()) {
    return std::nullopt;
  }
  return static_cast<std::uint32_t>(*parsed);
}

[[nodiscard]] bool option_value(const int argc, char* argv[], int& index, std::string_view& value) {
  if (index + 1 >= argc) {
    return false;
  }
  value = argv[++index];
  return true;
}

void print_error(const EncoderError& error) {
  std::cerr << "Error [" << naddle::encoding::to_string(error.code) << "]: " << error.summary
            << '\n';
  if (!error.action.empty()) {
    std::cerr << "Action: " << error.action << '\n';
  }
  if (!error.technical_detail.empty()) {
    std::cerr << "Detail: " << error.technical_detail << '\n';
  }
}

[[nodiscard]] bool parse_arguments(const int argc, char* argv[], EncoderRequest& request,
                                   bool& show_help) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view option = argv[index];
    if (option == "--help" || option == "-h") {
      show_help = true;
      return true;
    }
    if (option == "--allow-software") {
      request.require_hardware = false;
      continue;
    }
    if (option == "--no-low-latency") {
      request.settings.low_latency = false;
      continue;
    }

    std::string_view value;
    if (!option_value(argc, argv, index, value)) {
      std::cerr << "Missing value after " << option << ".\n";
      return false;
    }

    if (option == "--codec") {
      if (value == "h264") {
        request.settings.codec = VideoCodec::H264;
      } else if (value == "hevc" || value == "h265") {
        request.settings.codec = VideoCodec::Hevc;
      } else if (value == "av1") {
        request.settings.codec = VideoCodec::Av1;
      } else {
        std::cerr << "Unknown codec: " << value << ".\n";
        return false;
      }
    } else if (option == "--width") {
      if (!assign_uint32(value, request.settings.width)) {
        return false;
      }
    } else if (option == "--height") {
      if (!assign_uint32(value, request.settings.height)) {
        return false;
      }
    } else if (option == "--fps") {
      if (!parse_frame_rate(value, request.settings.frame_rate_numerator,
                            request.settings.frame_rate_denominator)) {
        return false;
      }
    } else if (option == "--bitrate") {
      const auto bitrate = parse_unsigned(value);
      if (!bitrate.has_value()) {
        return false;
      }
      request.settings.bitrate = *bitrate;
    } else if (option == "--rate-control") {
      if (value == "cbr") {
        request.settings.rate_control = RateControl::ConstantBitrate;
      } else if (value == "vbr") {
        request.settings.rate_control = RateControl::VariableBitrate;
      } else if (value == "quality") {
        request.settings.rate_control = RateControl::Quality;
      } else {
        std::cerr << "Unknown rate-control mode: " << value << ".\n";
        return false;
      }
    } else if (option == "--quality") {
      if (!assign_uint32(value, request.settings.quality)) {
        return false;
      }
    } else if (option == "--adapter-luid") {
      const auto luid = parse_unsigned(value);
      if (!luid.has_value()) {
        return false;
      }
      request.required_adapter_luid = *luid;
    } else if (option == "--vendor") {
      const auto vendor = parse_vendor(value);
      if (!vendor.has_value()) {
        return false;
      }
      request.required_vendor_id = *vendor;
    } else {
      std::cerr << "Unknown option: " << option << ".\n";
      return false;
    }
  }
  return true;
}

}  // namespace

int main(const int argc, char* argv[]) {
  EncoderRequest request;
  bool show_help = false;
  if (!parse_arguments(argc, argv, request, show_help)) {
    std::cerr << "Use --help to see valid options.\n";
    return 2;
  }
  if (show_help) {
    print_help();
    return EXIT_SUCCESS;
  }

  const EncoderError validation = naddle::encoding::validate_settings(request.settings);
  if (validation.code != EncoderErrorCode::None) {
    print_error(validation);
    return 2;
  }

  std::cout << "Naddle Media Foundation encoder diagnostic\n"
            << "Request: " << naddle::encoding::to_string(request.settings.codec) << ' '
            << request.settings.width << 'x' << request.settings.height << " @ "
            << request.settings.frame_rate_numerator << '/'
            << request.settings.frame_rate_denominator << " FPS, " << request.settings.bitrate
            << " bps, " << naddle::encoding::to_string(request.settings.rate_control)
            << ", low latency " << (request.settings.low_latency ? "on" : "off") << "\n\n";

  const auto discovery = naddle::encoding::discover_media_foundation_encoders(request);
  if (discovery.error.code != EncoderErrorCode::None) {
    print_error(discovery.error);
    return EXIT_FAILURE;
  }

  std::cout << "DXGI adapters (" << discovery.adapters.size() << ")\n";
  for (const auto& adapter : discovery.adapters) {
    std::cout << "  - " << adapter.name << "\n"
              << "    Vendor: " << naddle::encoding::vendor_name(adapter.vendor_id) << " (0x"
              << std::hex << std::uppercase << adapter.vendor_id << std::dec << ")\n"
              << "    LUID: 0x" << std::hex << std::uppercase << adapter.luid << std::dec << "\n"
              << "    Software adapter: " << (adapter.software ? "yes" : "no") << '\n';
  }

  std::cout << "\nEncoder configuration probes (" << discovery.candidates.size() << ")\n";
  for (const auto& candidate : discovery.candidates) {
    std::cout << "  - " << candidate.name << "\n"
              << "    Kind: " << (candidate.hardware ? "hardware" : "software") << '\n';
    if (candidate.adapter.has_value()) {
      std::cout << "    Adapter: " << candidate.adapter->name << "\n"
                << "    LUID: 0x" << std::hex << std::uppercase << candidate.adapter->luid
                << std::dec << '\n';
    }
    if (!candidate.activation_id.empty()) {
      std::cout << "    Transform: " << candidate.activation_id << '\n';
    }
    std::cout << "    Requested settings: "
              << (candidate.accepts_configuration ? "accepted" : "rejected") << '\n';
    if (!candidate.configuration_error.empty()) {
      std::cout << "    Reason: " << candidate.configuration_error << '\n';
    }
  }

  if (!discovery.warnings.empty()) {
    std::cout << "\nWarnings\n";
    for (const auto& warning : discovery.warnings) {
      std::cout << "  - " << warning << '\n';
    }
  }

  const auto selection = naddle::encoding::select_encoder(request, discovery.candidates);
  if (!selection.selected.has_value()) {
    std::cerr << '\n';
    print_error(selection.error);
    return EXIT_FAILURE;
  }

  std::cout << "\nSelected encoder: " << selection.selected->name;
  if (selection.selected->adapter.has_value()) {
    std::cout << " on " << selection.selected->adapter->name;
  }
  std::cout << "\nConfiguration probe: PASS\n";
  return EXIT_SUCCESS;
}
