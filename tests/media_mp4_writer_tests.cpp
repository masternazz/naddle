#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <naddle/media/mp4_writer.hpp>
#include <naddle/media/pcm_convert.hpp>
#include <optional>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

[[nodiscard]] std::uint32_t read_u32(const std::vector<std::byte>& bytes, const std::size_t offset) {
  std::uint32_t value = 0;
  for (std::size_t index = 0; index < 4; ++index) {
    value = (value << 8) | std::to_integer<std::uint8_t>(bytes[offset + index]);
  }
  return value;
}

[[nodiscard]] std::string read_tag(const std::vector<std::byte>& bytes, const std::size_t offset) {
  std::string tag;
  for (std::size_t index = 0; index < 4; ++index) {
    tag.push_back(static_cast<char>(std::to_integer<unsigned char>(bytes[offset + index])));
  }
  return tag;
}

// Walks the top-level boxes and returns their four-character types in order.
[[nodiscard]] std::vector<std::string> top_level_boxes(const std::vector<std::byte>& bytes) {
  std::vector<std::string> boxes;
  std::size_t cursor = 0;
  while (cursor + 8 <= bytes.size()) {
    const std::uint32_t size = read_u32(bytes, cursor);
    boxes.push_back(read_tag(bytes, cursor + 4));
    if (size < 8 || cursor + size > bytes.size()) {
      break;
    }
    cursor += size;
  }
  return boxes;
}

[[nodiscard]] bool contains_tag(const std::vector<std::byte>& bytes, const std::string& tag) {
  for (std::size_t index = 0; index + 4 <= bytes.size(); ++index) {
    if (read_tag(bytes, index) == tag) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] naddle::media::Mp4Sample video_sample(const bool sync) {
  // A minimal AVCC access unit: one four-byte length prefix and a NAL body.
  naddle::media::Mp4Sample sample;
  sample.data = {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{3},
                 std::byte{0x65}, std::byte{0x88}, std::byte{0x84}};
  sample.duration = 1'500;
  sample.sync = sync;
  return sample;
}

void test_video_only_mp4_structure() {
  naddle::media::Mp4VideoTrack video;
  video.width = 640;
  video.height = 360;
  video.avc_decoder_configuration = {std::byte{1}, std::byte{0x42}, std::byte{0}, std::byte{0x1E},
                                     std::byte{0xFF}, std::byte{0xE1}, std::byte{0}, std::byte{4},
                                     std::byte{0x67}, std::byte{0x42}, std::byte{0}, std::byte{0x1E},
                                     std::byte{1}, std::byte{0}, std::byte{4}, std::byte{0x68},
                                     std::byte{0xCE}, std::byte{0x3C}, std::byte{0x80}};
  video.samples = {video_sample(true), video_sample(false), video_sample(false)};

  const auto bytes = naddle::media::build_mp4(video, std::nullopt);
  expect(!bytes.empty(), "a video-only MP4 is produced");
  const auto boxes = top_level_boxes(bytes);
  expect(boxes.size() == 3 && boxes[0] == "ftyp" && boxes[1] == "mdat" && boxes[2] == "moov",
         "top-level boxes are ftyp, mdat, moov");
  expect(contains_tag(bytes, "avc1") && contains_tag(bytes, "avcC"),
         "the video sample description is present");
  expect(contains_tag(bytes, "stss"), "video has a sync-sample table");
  expect(!contains_tag(bytes, "mp4a"), "a video-only file has no audio sample entry");
}

void test_mp4_with_audio_has_two_tracks() {
  naddle::media::Mp4VideoTrack video;
  video.width = 1280;
  video.height = 720;
  video.avc_decoder_configuration = {std::byte{1}, std::byte{0x42}, std::byte{0}, std::byte{0x1E},
                                     std::byte{0xFF}, std::byte{0xE1}, std::byte{0}, std::byte{4},
                                     std::byte{0x67}, std::byte{0x42}, std::byte{0}, std::byte{0x1E},
                                     std::byte{1}, std::byte{0}, std::byte{4}, std::byte{0x68},
                                     std::byte{0xCE}, std::byte{0x3C}, std::byte{0x80}};
  video.samples = {video_sample(true), video_sample(false)};

  naddle::media::Mp4AudioTrack audio;
  audio.sample_rate = 48'000;
  audio.channel_count = 2;
  audio.timescale = 48'000;
  audio.audio_specific_config = {std::byte{0x11}, std::byte{0x90}};
  naddle::media::Mp4Sample aac;
  aac.data = std::vector<std::byte>(60, std::byte{0x21});
  aac.duration = 1'024;
  aac.sync = true;
  audio.samples = {aac, aac, aac};

  const auto bytes = naddle::media::build_mp4(video, audio);
  expect(!bytes.empty(), "an MP4 with audio is produced");
  expect(contains_tag(bytes, "mp4a") && contains_tag(bytes, "esds"),
         "the audio sample description and esds are present");
  int trak_count = 0;
  for (std::size_t index = 0; index + 4 <= bytes.size(); ++index) {
    if (read_tag(bytes, index) == "trak") {
      ++trak_count;
    }
  }
  expect(trak_count == 2, "the file has a video track and an audio track");
}

void test_empty_video_yields_no_file() {
  const naddle::media::Mp4VideoTrack video;
  expect(naddle::media::build_mp4(video, std::nullopt).empty(),
         "no video samples yields no MP4");
}

void test_pcm_downmix_and_resample_shape() {
  // 8-channel float at 96 kHz -> the converter must yield 16-bit stereo at 48 kHz (half the frames).
  const std::uint16_t channels = 8;
  const std::uint32_t rate = 96'000;
  const std::size_t frames = 960;  // 10 ms at 96 kHz.
  std::vector<std::byte> samples(frames * channels * sizeof(float), std::byte{0});
  const auto converted = naddle::media::convert_pcm_to_export_format(
      samples, naddle::media::PcmSampleFormat::float_32_le, rate, channels);
  // 960 input frames at 96 kHz downsampled to 48 kHz is about 480 stereo frames = 960 samples.
  expect(converted.size() >= 900 && converted.size() <= 1'000,
         "8ch/96k input becomes roughly 480 stereo frames at 48 kHz");
  expect(converted.size() % 2 == 0, "the output is interleaved stereo");
}

void test_mix_sums_sources_and_respects_offsets() {
  using namespace std::chrono_literals;
  // Two sources at full-ish level; the second starts 10 ms in (480 frames = 960 samples).
  naddle::media::MixSource first{.samples = std::vector<std::int16_t>(4'800, 1'000), .offset = 0ns};
  naddle::media::MixSource second{.samples = std::vector<std::int16_t>(4'800, 2'000),
                                  .offset = 10'000'000ns};
  const auto mixed = naddle::media::mix_export_audio({first, second});

  expect(mixed.size() == 960 + 4'800, "the mix spans the latest source's end");
  expect(mixed[0] == 1'000, "before the second source only the first contributes");
  expect(mixed[960] == 3'000, "overlapping regions are summed");
  expect(mixed.back() == 2'000, "after the first source ends only the second contributes");
}

void test_gain_conversion_from_decibels() {
  const double unity = naddle::media::gain_from_decibels(0.0);
  const double halved = naddle::media::gain_from_decibels(-6.0);
  const double doubled = naddle::media::gain_from_decibels(6.0);
  expect(unity > 0.999 && unity < 1.001, "0 dB is unity gain");
  expect(halved > 0.49 && halved < 0.51, "-6 dB roughly halves amplitude");
  expect(doubled > 1.98 && doubled < 2.01, "+6 dB roughly doubles amplitude");
}

void test_mix_applies_per_source_gain() {
  naddle::media::MixSource full{.samples = std::vector<std::int16_t>(100, 1'000), .gain = 1.0};
  naddle::media::MixSource half{.samples = std::vector<std::int16_t>(100, 1'000), .gain = 0.5};
  naddle::media::MixSource muted{.samples = std::vector<std::int16_t>(100, 1'000), .gain = 0.0};

  const auto attenuated = naddle::media::mix_export_audio({half});
  expect(!attenuated.empty() && attenuated[0] == 500, "a half-gain source is attenuated");

  const auto silenced = naddle::media::mix_export_audio({muted});
  expect(!silenced.empty() && silenced[0] == 0, "a muted source contributes nothing");

  const auto combined = naddle::media::mix_export_audio({full, muted});
  expect(!combined.empty() && combined[0] == 1'000,
         "muting one source leaves the other untouched");
}

void test_mix_clamps_instead_of_wrapping() {
  naddle::media::MixSource loud{.samples = std::vector<std::int16_t>(100, 30'000)};
  naddle::media::MixSource louder{.samples = std::vector<std::int16_t>(100, 30'000)};
  const auto mixed = naddle::media::mix_export_audio({loud, louder});
  expect(!mixed.empty() && mixed[0] == 32'767, "summed overflow clamps to full scale");
}

void test_packetize_produces_muxer_ready_packets() {
  using namespace std::chrono_literals;
  // One second of 48 kHz stereo.
  const std::vector<std::int16_t> samples(48'000 * 2, 0);
  const auto packets = naddle::media::packetize_export_audio(samples, 2, 0ns, 20ms);
  expect(packets.size() == 50, "one second at 20 ms per packet yields fifty packets");
  expect(packets.front().track_id == 2 && !packets.front().keyframe,
         "packets carry the track id and are not keyframes");
  expect(packets.front().timestamp == 0ns && packets.front().duration == 20'000'000ns,
         "the first packet starts at zero with a 20 ms duration");
  bool contiguous = true;
  for (std::size_t index = 1; index < packets.size(); ++index) {
    if (packets[index].timestamp != packets[index - 1].timestamp + packets[index - 1].duration) {
      contiguous = false;
    }
  }
  expect(contiguous, "packets are laid end to end without gaps or overlap");
}

}  // namespace

int main() {
  test_mix_sums_sources_and_respects_offsets();
  test_gain_conversion_from_decibels();
  test_mix_applies_per_source_gain();
  test_mix_clamps_instead_of_wrapping();
  test_packetize_produces_muxer_ready_packets();
  test_video_only_mp4_structure();
  test_mp4_with_audio_has_two_tracks();
  test_empty_video_yields_no_file();
  test_pcm_downmix_and_resample_shape();
  if (failures == 0) {
    std::cout << "All Naddle MP4 writer tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " MP4 writer test(s) failed.\n";
  return EXIT_FAILURE;
}
