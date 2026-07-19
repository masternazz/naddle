#include <Windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <naddle/media/detail/ebml.hpp>
#include <naddle/media/h264.hpp>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace naddle::media {
namespace {

constexpr std::uint64_t timestamp_scale_ns = 1;

[[nodiscard]] std::filesystem::path partial_for(const std::filesystem::path& final_path) {
  return final_path.parent_path() / (final_path.filename().wstring() + L".partial");
}

[[nodiscard]] bool path_exists(const std::filesystem::path& path) {
  return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

[[nodiscard]] std::optional<std::filesystem::path> quarantine_stale_partial(
    const std::filesystem::path& partial, std::string& error) {
  if (!path_exists(partial)) {
    return std::filesystem::path{};
  }
  for (std::uint32_t suffix = 1; suffix <= 10'000; ++suffix) {
    const auto candidate = partial.parent_path() /
                           (partial.filename().wstring() + L".stale." + std::to_wstring(suffix));
    if (path_exists(candidate)) {
      continue;
    }
    if (MoveFileExW(partial.c_str(), candidate.c_str(), MOVEFILE_WRITE_THROUGH)) {
      return candidate;
    }
    error = "Could not quarantine an existing partial Matroska segment.";
    return std::nullopt;
  }
  error = "No unique stale-partial quarantine name was available.";
  return std::nullopt;
}

[[nodiscard]] bool valid_config(const MatroskaMuxerConfig& config, std::string& error) {
  if (config.final_path.empty() || !config.final_path.is_absolute() ||
      config.final_path.extension() != L".mkv") {
    error = "Final Matroska path must be absolute and use the .mkv extension.";
    return false;
  }
  if (config.video.id == 0 || config.video.id > 126 || config.video.pixel_width == 0 ||
      config.video.pixel_width > 16'384 || config.video.pixel_height == 0 ||
      config.video.pixel_height > 16'384 ||
      config.video.default_frame_duration <= std::chrono::nanoseconds::zero() ||
      config.video.default_frame_duration > std::chrono::seconds(10)) {
    error = "H.264 track ID, dimensions, or default frame duration is invalid.";
    return false;
  }
  if (config.audio_tracks.size() > 16 || config.maximum_segment_bytes < 1U * 1024U * 1024U ||
      config.maximum_segment_bytes > default_maximum_segment_bytes) {
    error = "Audio-track count or segment byte limit is outside prototype bounds.";
    return false;
  }
  std::set<TrackId> track_ids{config.video.id};
  for (const auto& audio : config.audio_tracks) {
    if (audio.id == 0 || audio.id > 126 || !track_ids.insert(audio.id).second ||
        audio.name.empty() || audio.name.size() > 100 || audio.sample_rate < 8'000 ||
        audio.sample_rate > 384'000 || audio.channel_count == 0 || audio.channel_count > 32 ||
        pcm_bytes_per_sample(audio.format) == 0) {
      error = "PCM track ID, name, format, channel count, or sample rate is invalid.";
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::vector<std::byte> ebml_header() {
  std::vector<std::byte> payload;
  detail::append_uint_element(payload, 0x4286, 1);
  detail::append_uint_element(payload, 0x42F7, 1);
  detail::append_uint_element(payload, 0x42F2, 4);
  detail::append_uint_element(payload, 0x42F3, 8);
  detail::append_string_element(payload, 0x4282, "matroska");
  detail::append_uint_element(payload, 0x4287, 4);
  detail::append_uint_element(payload, 0x4285, 2);
  return detail::element(0x1A45DFA3, payload);
}

[[nodiscard]] std::vector<std::byte> track_entry(const H264TrackConfig& video,
                                                 const std::span<const std::byte> codec_private) {
  std::vector<std::byte> entry;
  detail::append_uint_element(entry, 0xD7, video.id);
  detail::append_uint_element(entry, 0x73C5, video.id);
  detail::append_uint_element(entry, 0x83, 1);
  detail::append_uint_element(entry, 0x9C, 0);
  detail::append_string_element(entry, 0x86, "V_MPEG4/ISO/AVC");
  detail::append_element(entry, 0x63A2, codec_private);
  detail::append_uint_element(entry, 0x23E383,
                              static_cast<std::uint64_t>(video.default_frame_duration.count()));
  std::vector<std::byte> dimensions;
  detail::append_uint_element(dimensions, 0xB0, video.pixel_width);
  detail::append_uint_element(dimensions, 0xBA, video.pixel_height);
  detail::append_element(entry, 0xE0, dimensions);
  return detail::element(0xAE, entry);
}

[[nodiscard]] std::vector<std::byte> track_entry(const PcmAudioTrackConfig& audio) {
  std::vector<std::byte> entry;
  detail::append_uint_element(entry, 0xD7, audio.id);
  detail::append_uint_element(entry, 0x73C5, audio.id);
  detail::append_uint_element(entry, 0x83, 2);
  detail::append_uint_element(entry, 0x9C, 0);
  detail::append_string_element(entry, 0x86, pcm_codec_id(audio.format));
  detail::append_string_element(entry, 0x536E, audio.name);
  std::vector<std::byte> format;
  detail::append_float64_element(format, 0xB5, static_cast<double>(audio.sample_rate));
  detail::append_uint_element(format, 0x9F, audio.channel_count);
  detail::append_uint_element(format, 0x6264, pcm_bit_depth(audio.format));
  detail::append_element(entry, 0xE1, format);
  return detail::element(0xAE, entry);
}

[[nodiscard]] std::vector<std::byte> packet_cluster(const EncodedPacket& packet,
                                                    const std::span<const std::byte> payload) {
  std::vector<std::byte> block;
  block.reserve(4 + payload.size());
  block.push_back(static_cast<std::byte>(0x80 | packet.track_id));
  block.push_back(std::byte{0});
  block.push_back(std::byte{0});
  block.push_back(packet.keyframe ? std::byte{0x80} : std::byte{0});
  block.insert(block.end(), payload.begin(), payload.end());

  std::vector<std::byte> cluster;
  detail::append_uint_element(cluster, 0xE7,
                              static_cast<std::uint64_t>(packet.timestamp.count()));
  detail::append_element(cluster, 0xA3, block);
  return detail::element(0x1F43B675, cluster);
}

}  // namespace

class MatroskaSegmentMuxer::Impl final {
 public:
  explicit Impl(MatroskaMuxerConfig config)
      : config_(std::move(config)), partial_path_(partial_for(config_.final_path)) {}

  ~Impl() {
    abort();
  }

  MuxerResult start() {
    if (state_ != MuxerState::idle) {
      return result(false, MuxerError::invalid_state, "Muxer has already been started.");
    }
    std::string config_error;
    if (!valid_config(config_, config_error)) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::invalid_configuration, std::move(config_error));
    }
    if (path_exists(config_.final_path)) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::publish_failed,
                    "Final Matroska path already exists and will not be overwritten.");
    }
    std::error_code directory_error;
    std::filesystem::create_directories(config_.final_path.parent_path(), directory_error);
    if (directory_error) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::io_error, "Could not create Matroska output directory.");
    }
    std::string stale_error;
    if (!quarantine_stale_partial(partial_path_, stale_error)) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::io_error, std::move(stale_error));
    }

    file_ = CreateFileW(partial_path_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::io_error, "Could not create partial Matroska segment.");
    }
    state_ = MuxerState::writing;

    if (!config_.video.parameter_sets_annex_b.empty()) {
      const auto parsed = parse_annex_b_access_unit(config_.video.parameter_sets_annex_b);
      std::string avcc_error;
      const auto avcc = parsed.succeeded()
                            ? make_avc_decoder_configuration_record(
                                  parsed.access_unit.sequence_parameter_sets,
                                  parsed.access_unit.picture_parameter_sets, &avcc_error)
                            : std::nullopt;
      if (!avcc) {
        return fail(MuxerError::missing_parameter_sets,
                    parsed.succeeded() ? avcc_error : parsed.error);
      }
      codec_private_ = *avcc;
      if (!write_header()) {
        return fail(MuxerError::io_error, "Could not write Matroska header and tracks.");
      }
    }
    return result(true, MuxerError::none, "Partial Matroska segment created.");
  }

  MuxerResult write_packet(const EncodedPacket& packet) {
    if (state_ != MuxerState::writing) {
      return result(false, MuxerError::invalid_state, "Muxer is not accepting packets.");
    }
    if (packet.track_id == 0 || packet.track_id > 126 || packet.timestamp.count() < 0 ||
        packet.duration <= std::chrono::nanoseconds::zero() ||
        packet.timestamp > maximum_segment_duration ||
        packet.timestamp + packet.duration > maximum_segment_duration ||
        packet.duration > std::chrono::seconds(10) || packet.data.empty()) {
      return fail(MuxerError::invalid_packet, "Packet identity, time, duration, or data is invalid.");
    }
    if (have_global_timestamp_ && packet.timestamp < global_timestamp_) {
      return fail(MuxerError::timestamp_regression,
                  "Packets must be submitted in global timestamp order.");
    }
    if (seen_track_[packet.track_id] && packet.timestamp < track_end_[packet.track_id]) {
      return fail(MuxerError::timestamp_regression,
                  "Packet overlaps or regresses on its encoded track.");
    }

    std::vector<std::byte> block_payload;
    if (packet.track_id == config_.video.id) {
      if (packet.data.size() > maximum_video_packet_bytes) {
        return fail(MuxerError::invalid_packet, "H.264 packet exceeds 16 MiB.");
      }
      const auto parsed = parse_annex_b_access_unit(packet.data);
      if (!parsed.succeeded()) {
        return fail(MuxerError::invalid_packet, parsed.error);
      }
      if (packet.keyframe != parsed.access_unit.contains_idr) {
        return fail(MuxerError::invalid_packet,
                    "H.264 keyframe flag must exactly identify an IDR access unit.");
      }
      if (!have_first_packet_ && (!packet.keyframe || packet.timestamp.count() != 0)) {
        return fail(MuxerError::non_decodable_start,
                    "The first packet must be a timestamp-zero H.264 IDR access unit.");
      }
      if (!header_written_) {
        std::string avcc_error;
        const auto avcc = make_avc_decoder_configuration_record(
            parsed.access_unit.sequence_parameter_sets, parsed.access_unit.picture_parameter_sets,
            &avcc_error);
        if (!avcc) {
          return fail(MuxerError::missing_parameter_sets,
                      "First IDR must carry SPS/PPS: " + avcc_error);
        }
        codec_private_ = *avcc;
        if (!write_header()) {
          return fail(MuxerError::io_error, "Could not write Matroska header and tracks.");
        }
      }
      block_payload = parsed.access_unit.avcc_payload;
    } else {
      const auto audio = std::ranges::find(config_.audio_tracks, packet.track_id,
                                           &PcmAudioTrackConfig::id);
      if (audio == config_.audio_tracks.end() || packet.keyframe ||
          packet.data.size() > maximum_audio_packet_bytes) {
        return fail(MuxerError::invalid_packet,
                    "PCM packet track, keyframe flag, or size is invalid.");
      }
      const std::size_t frame_size =
          pcm_bytes_per_sample(audio->format) * audio->channel_count;
      if (frame_size == 0 || packet.data.size() % frame_size != 0) {
        return fail(MuxerError::invalid_packet, "PCM packet is not sample-frame aligned.");
      }
      const std::uint64_t frame_count = packet.data.size() / frame_size;
      const std::uint64_t expected_ns =
          (frame_count * 1'000'000'000ULL + audio->sample_rate / 2) / audio->sample_rate;
      const auto difference = std::llabs(packet.duration.count() -
                                         static_cast<std::int64_t>(expected_ns));
      if (difference > 1) {
        return fail(MuxerError::invalid_packet,
                    "PCM packet duration does not match its sample-frame count.");
      }
      if (!have_first_packet_) {
        return fail(MuxerError::non_decodable_start,
                    "PCM cannot precede the initial H.264 IDR access unit.");
      }
      block_payload = packet.data;
    }

    const auto cluster = packet_cluster(packet, block_payload);
    if (bytes_written_ + cluster.size() > config_.maximum_segment_bytes) {
      return fail(MuxerError::segment_limit_exceeded, "Matroska segment byte limit exceeded.");
    }
    if (!write_all(cluster)) {
      return fail(MuxerError::io_error, "Could not append Matroska cluster.");
    }
    have_first_packet_ = true;
    have_global_timestamp_ = true;
    global_timestamp_ = packet.timestamp;
    seen_track_[packet.track_id] = true;
    track_end_[packet.track_id] = packet.timestamp + packet.duration;
    maximum_end_ = std::max(maximum_end_, track_end_[packet.track_id]);
    return result(true, MuxerError::none, "Packet written.");
  }

  MuxerResult finalize() {
    if (state_ != MuxerState::writing || !have_first_packet_ || !header_written_) {
      return fail(MuxerError::invalid_state, "A packet-bearing segment is required before finalize.");
    }
    if (!patch_float64(duration_offset_, static_cast<double>(maximum_end_.count())) ||
        !patch_segment_size() || !FlushFileBuffers(file_)) {
      return fail(MuxerError::io_error, "Could not finalize and flush Matroska metadata.");
    }
    CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;

    const auto validation = validate_matroska_segment(partial_path_, config_.maximum_segment_bytes);
    if (!validation.valid) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::validation_failed,
                    "Partial Matroska validation failed: " + validation.detail);
    }
    if (!MoveFileExW(partial_path_.c_str(), config_.final_path.c_str(), MOVEFILE_WRITE_THROUGH)) {
      state_ = MuxerState::failed;
      return result(false, MuxerError::publish_failed,
                    "Atomic Matroska publication failed; partial file was retained.");
    }
    state_ = MuxerState::finalized;
    return result(true, MuxerError::none, "Matroska segment finalized and published.",
                  config_.final_path);
  }

  void abort() {
    if (file_ != INVALID_HANDLE_VALUE) {
      FlushFileBuffers(file_);
      CloseHandle(file_);
      file_ = INVALID_HANDLE_VALUE;
    }
    if (state_ == MuxerState::writing) {
      state_ = MuxerState::aborted;
    }
  }

  [[nodiscard]] MuxerState state() const {
    return state_;
  }
  [[nodiscard]] const std::filesystem::path& final_path() const {
    return config_.final_path;
  }
  [[nodiscard]] const std::filesystem::path& partial_path() const {
    return partial_path_;
  }

 private:
  [[nodiscard]] MuxerResult result(const bool succeeded, const MuxerError error,
                                   std::string detail,
                                   std::filesystem::path path = {}) const {
    return MuxerResult{.succeeded = succeeded,
                       .error = error,
                       .detail = std::move(detail),
                       .path = std::move(path)};
  }

  [[nodiscard]] MuxerResult fail(const MuxerError error, std::string detail) {
    if (file_ != INVALID_HANDLE_VALUE) {
      FlushFileBuffers(file_);
      CloseHandle(file_);
      file_ = INVALID_HANDLE_VALUE;
    }
    state_ = MuxerState::failed;
    return result(false, error, std::move(detail), partial_path_);
  }

  [[nodiscard]] bool write_all(const std::span<const std::byte> bytes) {
    std::size_t position = 0;
    while (position < bytes.size()) {
      const DWORD request = static_cast<DWORD>(std::min<std::size_t>(
          bytes.size() - position, std::numeric_limits<DWORD>::max()));
      DWORD written = 0;
      if (!WriteFile(file_, bytes.data() + position, request, &written, nullptr) || written == 0) {
        return false;
      }
      position += written;
      bytes_written_ += written;
    }
    return true;
  }

  [[nodiscard]] bool write_header() {
    const auto ebml = ebml_header();
    if (!write_all(ebml)) {
      return false;
    }
    std::vector<std::byte> segment_header;
    detail::append_id(segment_header, 0x18538067);
    segment_size_offset_ = bytes_written_ + segment_header.size();
    detail::append_fixed_size_8(segment_header, 0);
    if (!write_all(segment_header)) {
      return false;
    }
    segment_payload_offset_ = bytes_written_;

    std::vector<std::byte> info_payload;
    detail::append_uint_element(info_payload, 0x2AD7B1, timestamp_scale_ns);
    detail::append_string_element(info_payload, 0x4D80, "Naddle");
    detail::append_string_element(info_payload, 0x5741, "Naddle");
    const std::size_t duration_in_payload = info_payload.size() + 3;
    detail::append_float64_element(info_payload, 0x4489, 0.0);
    const auto info = detail::element(0x1549A966, info_payload);
    const std::size_t info_header_size = info.size() - info_payload.size();
    duration_offset_ = bytes_written_ + info_header_size + duration_in_payload;
    if (!write_all(info)) {
      return false;
    }

    std::vector<std::byte> tracks;
    const auto video = track_entry(config_.video, codec_private_);
    tracks.insert(tracks.end(), video.begin(), video.end());
    for (const auto& audio : config_.audio_tracks) {
      const auto encoded = track_entry(audio);
      tracks.insert(tracks.end(), encoded.begin(), encoded.end());
    }
    const auto tracks_element = detail::element(0x1654AE6B, tracks);
    if (!write_all(tracks_element)) {
      return false;
    }
    header_written_ = true;
    return true;
  }

  [[nodiscard]] bool seek(const std::uint64_t position) const {
    LARGE_INTEGER target{};
    target.QuadPart = static_cast<LONGLONG>(position);
    return SetFilePointerEx(file_, target, nullptr, FILE_BEGIN) != FALSE;
  }

  [[nodiscard]] bool patch_float64(const std::uint64_t offset, const double value) {
    std::vector<std::byte> bytes;
    detail::append_big_endian(bytes, std::bit_cast<std::uint64_t>(value), 8);
    const std::uint64_t end = bytes_written_;
    DWORD written = 0;
    const bool patched = seek(offset) &&
                         WriteFile(file_, bytes.data(), static_cast<DWORD>(bytes.size()), &written,
                                   nullptr) &&
                         written == static_cast<DWORD>(bytes.size()) && seek(end);
    return patched;
  }

  [[nodiscard]] bool patch_segment_size() {
    const std::uint64_t segment_size = bytes_written_ - segment_payload_offset_;
    std::vector<std::byte> bytes;
    if (!detail::append_fixed_size_8(bytes, segment_size)) {
      return false;
    }
    const std::uint64_t end = bytes_written_;
    DWORD written = 0;
    return seek(segment_size_offset_) &&
           WriteFile(file_, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
           written == static_cast<DWORD>(bytes.size()) && seek(end);
  }

  MatroskaMuxerConfig config_;
  std::filesystem::path partial_path_;
  HANDLE file_{INVALID_HANDLE_VALUE};
  MuxerState state_{MuxerState::idle};
  std::vector<std::byte> codec_private_;
  std::uint64_t bytes_written_{};
  std::uint64_t segment_size_offset_{};
  std::uint64_t segment_payload_offset_{};
  std::uint64_t duration_offset_{};
  bool header_written_{};
  bool have_first_packet_{};
  bool have_global_timestamp_{};
  std::chrono::nanoseconds global_timestamp_{};
  std::chrono::nanoseconds maximum_end_{};
  std::array<bool, 127> seen_track_{};
  std::array<std::chrono::nanoseconds, 127> track_end_{};
};

MatroskaSegmentMuxer::MatroskaSegmentMuxer(MatroskaMuxerConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}
MatroskaSegmentMuxer::~MatroskaSegmentMuxer() = default;

MuxerResult MatroskaSegmentMuxer::start() {
  return impl_->start();
}
MuxerResult MatroskaSegmentMuxer::write_packet(const EncodedPacket& packet) {
  return impl_->write_packet(packet);
}
MuxerResult MatroskaSegmentMuxer::finalize() {
  return impl_->finalize();
}
void MatroskaSegmentMuxer::abort() {
  impl_->abort();
}
MuxerState MatroskaSegmentMuxer::state() const {
  return impl_->state();
}
const std::filesystem::path& MatroskaSegmentMuxer::final_path() const {
  return impl_->final_path();
}
const std::filesystem::path& MatroskaSegmentMuxer::partial_path() const {
  return impl_->partial_path();
}

std::string_view to_string(const MuxerState state) {
  switch (state) {
    case MuxerState::idle:
      return "idle";
    case MuxerState::writing:
      return "writing";
    case MuxerState::finalized:
      return "finalized";
    case MuxerState::failed:
      return "failed";
    case MuxerState::aborted:
      return "aborted";
    default:
      return "unknown";
  }
}

std::string_view to_string(const MuxerError error) {
  switch (error) {
    case MuxerError::none:
      return "none";
    case MuxerError::invalid_configuration:
      return "invalid configuration";
    case MuxerError::invalid_state:
      return "invalid state";
    case MuxerError::invalid_packet:
      return "invalid packet";
    case MuxerError::missing_parameter_sets:
      return "missing parameter sets";
    case MuxerError::non_decodable_start:
      return "non-decodable start";
    case MuxerError::timestamp_regression:
      return "timestamp regression";
    case MuxerError::segment_limit_exceeded:
      return "segment limit exceeded";
    case MuxerError::io_error:
      return "I/O error";
    case MuxerError::validation_failed:
      return "validation failed";
    case MuxerError::publish_failed:
      return "publish failed";
    default:
      return "unknown";
  }
}

}  // namespace naddle::media
