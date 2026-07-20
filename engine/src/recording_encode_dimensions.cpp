#include <algorithm>
#include <naddle/recording/replay_recorder.hpp>

namespace naddle::recording {
namespace {

[[nodiscard]] std::uint32_t even_floor(const std::uint32_t value) {
  return value - value % 2U;
}

}  // namespace

EncodeDimensions fit_encode_dimensions(const std::uint32_t source_width,
                                       const std::uint32_t source_height,
                                       const std::uint32_t maximum_width,
                                       const std::uint32_t maximum_height) {
  const EncodeDimensions source{.width = even_floor(source_width),
                                .height = even_floor(source_height)};
  if (source.width == 0 || source.height == 0) {
    return source;
  }
  if (maximum_width == 0 || maximum_height == 0) {
    return source;
  }
  if (source.width <= maximum_width && source.height <= maximum_height) {
    return source;  // Already inside the ceiling; never upscale.
  }

  // Scale by whichever axis is more constrained so the result fits inside both limits.
  const double width_scale = static_cast<double>(maximum_width) / source.width;
  const double height_scale = static_cast<double>(maximum_height) / source.height;
  const double scale = std::min(width_scale, height_scale);

  const auto scaled_width = even_floor(static_cast<std::uint32_t>(source.width * scale));
  const auto scaled_height = even_floor(static_cast<std::uint32_t>(source.height * scale));
  return EncodeDimensions{.width = std::max<std::uint32_t>(scaled_width, 2),
                          .height = std::max<std::uint32_t>(scaled_height, 2)};
}

}  // namespace naddle::recording
