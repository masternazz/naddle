#include <cstdlib>
#include <iostream>
#include <naddle/config/settings.hpp>
#include <naddle/system/recommendation.hpp>

namespace {

constexpr std::uint64_t gib = 1024ULL * 1024ULL * 1024ULL;

void require(const bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

naddle::RecommendationInput capable_input() {
  naddle::RecommendationInput input;
  input.capabilities.graphics_adapters.push_back(naddle::GraphicsAdapter{
      .name = "Test GPU",
      .vendor = "Test",
      .vendor_id = 1,
      .dedicated_video_memory = 8 * gib,
      .shared_system_memory = 8 * gib,
      .software = false,
  });
  input.capabilities.video_encoders.push_back(
      naddle::VideoEncoder{.name = "Test AVC", .codec = "H.264", .hardware = true});
  input.capabilities.audio.active_outputs = 1;
  input.capabilities.audio.active_inputs = 1;
  input.source_width = 3840;
  input.source_height = 2160;
  input.storage_capacity_known = true;
  input.storage_bytes_available = 40 * gib;
  input.storage_directory = "clips";
  return input;
}

}  // namespace

int main() {
  {
    const auto result = naddle::recommend_first_run_profile(capable_input());
    require(result.recorder_supported, "capable hardware should be supported");
    require(result.settings.video.width == 2560 && result.settings.video.height == 1440,
            "high-end profile should cap a 4K source at 1440p");
    require(result.settings.video.frames_per_second == 60,
            "high-end profile should recommend 60 FPS");
    require(!naddle::has_validation_errors(naddle::validate_settings(result.settings)),
            "recommended profile must pass shared validation");
  }

  {
    auto input = capable_input();
    input.capabilities.graphics_adapters.front().dedicated_video_memory = 3 * gib;
    input.source_width = 3440;
    input.source_height = 1440;
    const auto result = naddle::recommend_first_run_profile(input);
    require(result.settings.video.width == 1920 && result.settings.video.height == 802,
            "ultrawide source should retain its aspect ratio under the 1080p ceiling");
    require(!naddle::has_validation_errors(naddle::validate_settings(result.settings)),
            "aspect-fitted profile must pass validation");
  }

  {
    auto input = capable_input();
    input.capabilities.video_encoders.clear();
    const auto result = naddle::recommend_first_run_profile(input);
    require(!result.recorder_supported, "missing hardware encoder must be explicit");
    require(result.settings.video.frames_per_second == 30,
            "unsupported hardware should still receive safe editable defaults");
  }

  {
    auto input = capable_input();
    input.storage_bytes_available = 2 * gib;
    const auto result = naddle::recommend_first_run_profile(input);
    require(!result.recorder_supported, "insufficient storage must block first-run completion");
    require(!naddle::has_validation_errors(naddle::validate_settings(result.settings)),
            "even blocked recommendations should remain structurally valid");
  }

  std::cout << "system recommendation tests passed\n";
  return EXIT_SUCCESS;
}
