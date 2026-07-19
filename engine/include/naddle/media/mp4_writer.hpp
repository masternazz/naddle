#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace naddle::media {

struct Mp4Sample {
  std::vector<std::byte> data;
  std::uint32_t duration{};  // In the owning track's timescale.
  bool sync{};
};

struct Mp4VideoTrack {
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t timescale{90'000};
  std::vector<std::byte> avc_decoder_configuration;  // The avcC record.
  std::vector<Mp4Sample> samples;
};

struct Mp4AudioTrack {
  std::uint32_t sample_rate{};
  std::uint16_t channel_count{};
  std::uint32_t timescale{};
  std::vector<std::byte> audio_specific_config;
  std::vector<Mp4Sample> samples;
};

// Assembles a progressive (non-fragmented) MP4/ISOBMFF file with an H.264 (avc1) video track and an
// optional AAC (mp4a) audio track. Video and audio samples are stored verbatim; no transcoding
// happens here. Returns the complete file bytes, or an empty vector if the video track is empty.
[[nodiscard]] std::vector<std::byte> build_mp4(const Mp4VideoTrack& video,
                                               const std::optional<Mp4AudioTrack>& audio);

[[nodiscard]] bool write_mp4_file(const std::filesystem::path& path, const Mp4VideoTrack& video,
                                  const std::optional<Mp4AudioTrack>& audio, std::string& error);

}  // namespace naddle::media
