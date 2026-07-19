#include <Windows.h>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <naddle/encoding/hardware_h264_sample.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace {

class TemporaryOutput final {
 public:
  explicit TemporaryOutput(std::filesystem::path path) : path_(std::move(path)) {}
  ~TemporaryOutput() {
    std::error_code error;
    std::filesystem::remove(path_, error);
  }

  TemporaryOutput(const TemporaryOutput&) = delete;
  TemporaryOutput& operator=(const TemporaryOutput&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

 private:
  std::filesystem::path path_;
};

[[nodiscard]] std::filesystem::path make_output_path() {
  return std::filesystem::temp_directory_path() /
         ("naddle-hardware-h264-" + std::to_string(GetCurrentProcessId()) + "-" +
          std::to_string(GetTickCount64()) + ".h264");
}

[[nodiscard]] std::vector<std::byte> read_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  const std::vector<char> characters{std::istreambuf_iterator<char>{input},
                                     std::istreambuf_iterator<char>{}};
  std::vector<std::byte> bytes;
  bytes.reserve(characters.size());
  for (const char character : characters) {
    bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
  }
  return bytes;
}

void print_result(const naddle::encoding::HardwareH264SampleResult& result) {
  std::cout << "status: " << naddle::encoding::to_string(result.status) << '\n'
            << "detail: " << result.detail << '\n';
  if (!result.adapter_name.empty()) {
    std::cout << "adapter: " << result.adapter_name << '\n';
  }
  if (!result.encoder_name.empty()) {
    std::cout << "encoder: " << result.encoder_name << '\n';
  }
  std::cout << "submitted frames: " << result.submitted_frames << '\n'
            << "output samples: " << result.output_samples << '\n'
            << "encoded bytes: " << result.encoded_bytes << '\n'
            << "NAL units: " << result.inspection.nal_unit_count << '\n'
            << "SPS/PPS: " << (result.inspection.has_sequence_parameter_set ? "yes" : "no") << '/'
            << (result.inspection.has_picture_parameter_set ? "yes" : "no") << '\n'
            << "VCL frame: "
            << ((result.inspection.has_idr_frame || result.inspection.has_non_idr_frame) ? "yes"
                                                                                         : "no")
            << '\n';
}

}  // namespace

int main() {
  try {
    TemporaryOutput output{make_output_path()};

    naddle::encoding::HardwareH264SampleOptions options;
    options.width = 320;
    options.height = 180;
    options.frames_per_second = 30;
    options.frame_count = 30;
    options.bitrate = 2'000'000;
    options.event_timeout = std::chrono::seconds{15};
    options.output_path = output.path();

    const auto result = naddle::encoding::encode_hardware_h264_sample(options);
    print_result(result);

    if (result.status == naddle::encoding::HardwareSampleStatus::HardwareUnavailable) {
      std::cout << "availability: unavailable (no adapter-matched hardware H.264 MFT)\n";
      return 2;
    }
    if (result.status != naddle::encoding::HardwareSampleStatus::Succeeded) {
      std::cerr << "availability: hardware encoder found, but sample encoding failed\n";
      return EXIT_FAILURE;
    }

    std::error_code file_error;
    const auto file_size = std::filesystem::file_size(output.path(), file_error);
    if (file_error || file_size == 0 || file_size != result.encoded_bytes) {
      std::cerr << "saved stream validation failed\n";
      return EXIT_FAILURE;
    }

    const auto saved_bytes = read_file(output.path());
    const auto saved_inspection = naddle::encoding::inspect_annex_b_h264(saved_bytes);
    if (!saved_inspection.valid) {
      std::cerr << "saved stream is not valid Annex-B H.264: " << saved_inspection.detail << '\n';
      return EXIT_FAILURE;
    }

    if (!std::filesystem::remove(output.path(), file_error) || file_error ||
        std::filesystem::exists(output.path())) {
      std::cerr << "temporary stream cleanup failed\n";
      return EXIT_FAILURE;
    }

    std::cout << "availability: supported\n"
              << "saved stream: verified non-empty Annex-B\n"
              << "cleanup: verified\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "encode sample doctor error: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
