#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mferror.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <naddle/media/matroska_reader.hpp>
#include <naddle/media/mp4_export.hpp>
#include <naddle/media/mp4_writer.hpp>
#include <naddle/media/pcm_convert.hpp>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace naddle::media {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t video_timescale = 90'000;
constexpr std::string_view avc_codec_id = "V_MPEG4/ISO/AVC";

class MediaFoundation final {
 public:
  MediaFoundation()
      : com_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)),
        mf_(MFStartup(MF_VERSION, MFSTARTUP_LITE)) {}
  ~MediaFoundation() {
    if (SUCCEEDED(mf_)) {
      MFShutdown();
    }
    if (com_ == S_OK || com_ == S_FALSE) {
      CoUninitialize();
    }
  }
  MediaFoundation(const MediaFoundation&) = delete;
  MediaFoundation& operator=(const MediaFoundation&) = delete;
  [[nodiscard]] bool available() const noexcept {
    return (SUCCEEDED(com_) || com_ == RPC_E_CHANGED_MODE) && SUCCEEDED(mf_);
  }

 private:
  HRESULT com_;
  HRESULT mf_;
};

[[nodiscard]] std::optional<PcmSampleFormat> pcm_format_of(const ReaderTrack& track) {
  if (track.codec_id == "A_PCM/FLOAT/IEEE") {
    return PcmSampleFormat::float_32_le;
  }
  if (track.codec_id == "A_PCM/INT/LIT") {
    switch (track.bit_depth) {
      case 16:
        return PcmSampleFormat::signed_16_le;
      case 24:
        return PcmSampleFormat::signed_24_le;
      case 32:
        return PcmSampleFormat::signed_32_le;
      default:
        return std::nullopt;
    }
  }
  return std::nullopt;
}

// The AudioSpecificConfig for AAC-LC at 48 kHz stereo: object type 2, sampling index 3, channels 2.
[[nodiscard]] std::vector<std::byte> aac_lc_48k_stereo_config() {
  return {std::byte{0x11}, std::byte{0x90}};
}

// Encodes interleaved 16-bit stereo 48 kHz PCM into raw AAC access units using the system AAC MFT.
class AacEncoder final {
 public:
  [[nodiscard]] bool start() {
    ComPtr<IMFTransform> transform;
    if (FAILED(CoCreateInstance(CLSID_AACMFTEncoder, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&transform)))) {
      return false;
    }
    transform_ = transform;

    ComPtr<IMFMediaType> output;
    if (FAILED(MFCreateMediaType(&output))) {
      return false;
    }
    output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    output->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, export_sample_rate);
    output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, export_channel_count);
    output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16'000);  // 128 kbps.
    output->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);                 // Raw AAC.
    output->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
    if (FAILED(transform_->SetOutputType(0, output.Get(), 0))) {
      return false;
    }

    ComPtr<IMFMediaType> input;
    if (FAILED(MFCreateMediaType(&input))) {
      return false;
    }
    input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    input->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    input->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    input->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, export_sample_rate);
    input->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, export_channel_count);
    if (FAILED(transform_->SetInputType(0, input.Get(), 0))) {
      return false;
    }
    transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    return true;
  }

  // Feeds all PCM and drains AAC frames. Each returned Mp4Sample is one AAC access unit (1024
  // samples, so a fixed duration in the 48 kHz timescale).
  [[nodiscard]] bool encode(const std::vector<std::int16_t>& pcm, std::vector<Mp4Sample>& frames) {
    const auto* raw = reinterpret_cast<const BYTE*>(pcm.data());
    const DWORD total = static_cast<DWORD>(pcm.size() * sizeof(std::int16_t));
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(total, &buffer))) {
      return false;
    }
    BYTE* data = nullptr;
    buffer->Lock(&data, nullptr, nullptr);
    std::copy_n(raw, total, data);
    buffer->Unlock();
    buffer->SetCurrentLength(total);

    ComPtr<IMFSample> sample;
    MFCreateSample(&sample);
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(0);
    if (FAILED(transform_->ProcessInput(0, sample.Get(), 0))) {
      return false;
    }
    transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    return drain(frames);
  }

 private:
  [[nodiscard]] bool drain(std::vector<Mp4Sample>& frames) {
    MFT_OUTPUT_STREAM_INFO info{};
    transform_->GetOutputStreamInfo(0, &info);
    const bool provides = (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
    while (true) {
      ComPtr<IMFSample> sample;
      ComPtr<IMFMediaBuffer> buffer;
      if (!provides) {
        MFCreateSample(&sample);
        MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 8'192), &buffer);
        sample->AddBuffer(buffer.Get());
      }
      MFT_OUTPUT_DATA_BUFFER output{};
      output.pSample = sample.Get();
      DWORD status = 0;
      const HRESULT result = transform_->ProcessOutput(0, 1, &output, &status);
      if (output.pEvents != nullptr) {
        output.pEvents->Release();
      }
      if (result == MF_E_TRANSFORM_NEED_MORE_INPUT) {
        return true;
      }
      if (FAILED(result)) {
        return false;
      }
      IMFSample* produced = output.pSample;
      ComPtr<IMFSample> owned;
      if (produced != nullptr && produced != sample.Get()) {
        owned.Attach(produced);
      }
      ComPtr<IMFMediaBuffer> contiguous;
      produced->ConvertToContiguousBuffer(&contiguous);
      BYTE* bytes = nullptr;
      DWORD length = 0;
      contiguous->Lock(&bytes, nullptr, &length);
      Mp4Sample frame;
      frame.data.assign(reinterpret_cast<const std::byte*>(bytes),
                        reinterpret_cast<const std::byte*>(bytes) + length);
      frame.duration = 1'024;  // AAC access unit length in the 48 kHz timescale.
      frame.sync = true;
      contiguous->Unlock();
      if (!frame.data.empty()) {
        frames.push_back(std::move(frame));
      }
    }
  }

  ComPtr<IMFTransform> transform_;
};

[[nodiscard]] Mp4ExportResult fail(const Mp4ExportError error, std::string detail) {
  return Mp4ExportResult{.error = error, .detail = std::move(detail)};
}

}  // namespace

std::string_view to_string(const Mp4ExportError error) noexcept {
  switch (error) {
    case Mp4ExportError::none:
      return "none";
    case Mp4ExportError::read_failed:
      return "read-failed";
    case Mp4ExportError::no_video_track:
      return "no-video-track";
    case Mp4ExportError::audio_encode_failed:
      return "audio-encode-failed";
    case Mp4ExportError::write_failed:
      return "write-failed";
  }
  return "unknown";
}

Mp4ExportResult export_clip_to_mp4(const std::filesystem::path& input,
                                   const std::filesystem::path& output,
                                   const Mp4ExportOptions& options) {
  const auto contents = read_matroska_file(input);
  if (!contents.ok) {
    return fail(Mp4ExportError::read_failed, contents.error);
  }
  const auto video_track = std::ranges::find_if(contents.tracks, [](const ReaderTrack& track) {
    return track.type == 1 && track.codec_id == avc_codec_id;
  });
  if (video_track == contents.tracks.end() || video_track->codec_private.empty()) {
    return fail(Mp4ExportError::no_video_track, "The clip has no H.264 video track.");
  }

  // Video: remux the AVCC blocks unchanged, with durations from the spacing between frames.
  Mp4VideoTrack video;
  video.width = video_track->pixel_width;
  video.height = video_track->pixel_height;
  video.timescale = video_timescale;
  video.avc_decoder_configuration = video_track->codec_private;

  std::vector<std::chrono::nanoseconds> video_times;
  std::vector<const ReaderBlock*> video_blocks;
  for (const ReaderBlock& block : contents.blocks) {
    if (block.track_number == video_track->number) {
      video_blocks.push_back(&block);
      video_times.push_back(block.timestamp);
    }
  }
  if (video_blocks.empty()) {
    return fail(Mp4ExportError::no_video_track, "The clip has no video samples.");
  }
  const auto to_ticks = [](const std::chrono::nanoseconds value) {
    return static_cast<std::uint32_t>(value.count() * static_cast<std::int64_t>(video_timescale) /
                                      1'000'000'000LL);
  };
  for (std::size_t index = 0; index < video_blocks.size(); ++index) {
    const auto duration = index + 1 < video_blocks.size()
                              ? to_ticks(video_times[index + 1] - video_times[index])
                              : video_timescale / 60U;
    video.samples.push_back({.data = video_blocks[index]->payload,
                             .duration = std::max<std::uint32_t>(duration, 1),
                             .sync = video_blocks[index]->keyframe});
  }

  // Audio: without adjustments the clip's existing compatibility mix is exported as-is. With
  // adjustments the isolated tracks are remixed so mutes and gains take effect.
  std::optional<Mp4AudioTrack> audio;
  {
    std::vector<MixSource> sources;
    const bool remix = !options.audio_mix.empty();
    for (const ReaderTrack& track : contents.tracks) {
      if (track.type != 2) {
        continue;
      }
      const auto format = pcm_format_of(track);
      if (!format.has_value()) {
        continue;
      }
      // The pre-built mix would double-count the isolated sources, so remixing skips it.
      const bool is_compatibility_mix = track.name == "Mix";
      if (remix == is_compatibility_mix) {
        continue;
      }

      double gain = 1.0;
      if (remix) {
        const auto adjustment =
            std::ranges::find_if(options.audio_mix, [&](const AudioTrackMix& entry) {
              return entry.track_name == track.name;
            });
        if (adjustment != options.audio_mix.end()) {
          gain = adjustment->muted ? 0.0 : gain_from_decibels(adjustment->gain_db);
        }
      }

      std::vector<std::byte> pcm;
      std::chrono::nanoseconds offset{};
      bool first_block = true;
      for (const ReaderBlock& block : contents.blocks) {
        if (block.track_number != track.number) {
          continue;
        }
        if (first_block) {
          offset = block.timestamp;
          first_block = false;
        }
        pcm.insert(pcm.end(), block.payload.begin(), block.payload.end());
      }
      if (pcm.empty()) {
        continue;
      }
      sources.push_back(MixSource{
          .samples = convert_pcm_to_export_format(pcm, *format, track.sample_rate,
                                                  track.channel_count),
          .offset = offset,
          .gain = gain,
      });
      if (!remix) {
        break;  // The compatibility mix alone is the whole track.
      }
    }

    if (!sources.empty()) {
      const auto converted = sources.size() == 1 && sources.front().gain == 1.0
                                 ? sources.front().samples
                                 : mix_export_audio(sources);
      if (!converted.empty()) {
        MediaFoundation media_foundation;
        AacEncoder encoder;
        std::vector<Mp4Sample> frames;
        if (media_foundation.available() && encoder.start() && encoder.encode(converted, frames) &&
            !frames.empty()) {
          Mp4AudioTrack track;
          track.sample_rate = export_sample_rate;
          track.channel_count = export_channel_count;
          track.timescale = export_sample_rate;
          track.audio_specific_config = aac_lc_48k_stereo_config();
          track.samples = std::move(frames);
          audio = std::move(track);
        }
      }
    }
  }

  std::string error;
  if (!write_mp4_file(output, video, audio, error)) {
    return fail(Mp4ExportError::write_failed, error);
  }

  const auto duration = video_times.back() - video_times.front();
  return Mp4ExportResult{.succeeded = true,
                         .detail = audio.has_value() ? "Clip exported to MP4 with AAC audio."
                                                     : "Clip exported to a video-only MP4.",
                         .path = output,
                         .duration = duration,
                         .has_audio = audio.has_value()};
}

}  // namespace naddle::media
