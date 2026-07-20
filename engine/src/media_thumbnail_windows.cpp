#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wincodec.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <naddle/media/matroska_reader.hpp>
#include <naddle/media/thumbnail.hpp>
#include <optional>
#include <ranges>
#include <vector>

namespace naddle::media {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::string_view avc_codec_id = "V_MPEG4/ISO/AVC";

class MediaFoundationScope final {
 public:
  MediaFoundationScope()
      : com_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)),
        mf_(MFStartup(MF_VERSION, MFSTARTUP_LITE)) {}
  ~MediaFoundationScope() {
    if (SUCCEEDED(mf_)) {
      MFShutdown();
    }
    if (com_ == S_OK || com_ == S_FALSE) {
      CoUninitialize();
    }
  }
  MediaFoundationScope(const MediaFoundationScope&) = delete;
  MediaFoundationScope& operator=(const MediaFoundationScope&) = delete;
  [[nodiscard]] bool available() const noexcept {
    return (SUCCEEDED(com_) || com_ == RPC_E_CHANGED_MODE) && SUCCEEDED(mf_);
  }

 private:
  HRESULT com_;
  HRESULT mf_;
};

void append_start_code(std::vector<std::byte>& output) {
  output.insert(output.end(), {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}});
}

// Converts AVCC length-prefixed NAL units into Annex-B, which the decoder accepts directly.
[[nodiscard]] bool append_avcc_as_annex_b(const std::vector<std::byte>& payload,
                                          std::vector<std::byte>& output) {
  std::size_t position = 0;
  while (position + 4 <= payload.size()) {
    std::uint32_t length = 0;
    for (std::size_t index = 0; index < 4; ++index) {
      length = (length << 8) | std::to_integer<std::uint8_t>(payload[position + index]);
    }
    position += 4;
    if (length == 0 || length > payload.size() - position) {
      return false;
    }
    append_start_code(output);
    output.insert(output.end(), payload.begin() + static_cast<std::ptrdiff_t>(position),
                  payload.begin() + static_cast<std::ptrdiff_t>(position + length));
    position += length;
  }
  return position == payload.size();
}

// Extracts the SPS and PPS from an AVCDecoderConfigurationRecord as Annex-B units.
[[nodiscard]] bool append_parameter_sets(const std::vector<std::byte>& codec_private,
                                         std::vector<std::byte>& output) {
  if (codec_private.size() < 6) {
    return false;
  }
  std::size_t position = 5;
  const auto append_set = [&]() {
    if (position + 2 > codec_private.size()) {
      return false;
    }
    const std::size_t length = (std::to_integer<std::size_t>(codec_private[position]) << 8) |
                               std::to_integer<std::size_t>(codec_private[position + 1]);
    position += 2;
    if (length == 0 || position + length > codec_private.size()) {
      return false;
    }
    append_start_code(output);
    output.insert(output.end(), codec_private.begin() + static_cast<std::ptrdiff_t>(position),
                  codec_private.begin() + static_cast<std::ptrdiff_t>(position + length));
    position += length;
    return true;
  };
  const auto sps_count = std::to_integer<std::uint8_t>(codec_private[position]) & 0x1F;
  ++position;
  for (int index = 0; index < sps_count; ++index) {
    if (!append_set()) {
      return false;
    }
  }
  if (position >= codec_private.size()) {
    return false;
  }
  const auto pps_count = std::to_integer<std::uint8_t>(codec_private[position]);
  ++position;
  for (int index = 0; index < pps_count; ++index) {
    if (!append_set()) {
      return false;
    }
  }
  return true;
}

struct DecodedFrame {
  std::vector<std::uint8_t> bgra;
  std::uint32_t width{};
  std::uint32_t height{};
};

[[nodiscard]] std::uint8_t clamp_byte(const int value) {
  return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

// Converts NV12 to BGRA using the BT.709 studio-range coefficients the encoder tags frames with.
void nv12_to_bgra(const std::uint8_t* data, const std::size_t pitch, const std::uint32_t width,
                  const std::uint32_t height, std::vector<std::uint8_t>& bgra) {
  bgra.resize(static_cast<std::size_t>(width) * height * 4);
  const std::uint8_t* chroma_plane = data + pitch * height;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      const int luma = static_cast<int>(data[y * pitch + x]) - 16;
      const std::size_t chroma_offset = (y / 2) * pitch + (x / 2) * 2;
      const int cb = static_cast<int>(chroma_plane[chroma_offset]) - 128;
      const int cr = static_cast<int>(chroma_plane[chroma_offset + 1]) - 128;
      const int scaled = 298 * luma;
      const int red = (scaled + 459 * cr + 128) >> 8;
      const int green = (scaled - 55 * cb - 136 * cr + 128) >> 8;
      const int blue = (scaled + 541 * cb + 128) >> 8;
      const std::size_t index = (static_cast<std::size_t>(y) * width + x) * 4;
      bgra[index] = clamp_byte(blue);
      bgra[index + 1] = clamp_byte(green);
      bgra[index + 2] = clamp_byte(red);
      bgra[index + 3] = 255;
    }
  }
}

// Runs the system H.264 decoder over one Annex-B access unit and returns the decoded image.
[[nodiscard]] std::optional<DecodedFrame> decode_keyframe(const std::vector<std::byte>& annex_b,
                                                          const std::uint32_t width,
                                                          const std::uint32_t height) {
  ComPtr<IMFTransform> decoder;
  if (FAILED(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&decoder)))) {
    return std::nullopt;
  }

  ComPtr<IMFMediaType> input;
  if (FAILED(MFCreateMediaType(&input))) {
    return std::nullopt;
  }
  input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
  MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, width, height);
  input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  if (FAILED(decoder->SetInputType(0, input.Get(), 0))) {
    return std::nullopt;
  }

  // Pick the first NV12 output the decoder offers.
  for (DWORD index = 0;; ++index) {
    ComPtr<IMFMediaType> candidate;
    if (FAILED(decoder->GetOutputAvailableType(0, index, &candidate))) {
      return std::nullopt;
    }
    GUID subtype{};
    candidate->GetGUID(MF_MT_SUBTYPE, &subtype);
    if (subtype == MFVideoFormat_NV12 && SUCCEEDED(decoder->SetOutputType(0, candidate.Get(), 0))) {
      break;
    }
  }

  ComPtr<IMFMediaBuffer> buffer;
  if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(annex_b.size()), &buffer))) {
    return std::nullopt;
  }
  BYTE* raw = nullptr;
  buffer->Lock(&raw, nullptr, nullptr);
  std::copy_n(reinterpret_cast<const BYTE*>(annex_b.data()), annex_b.size(), raw);
  buffer->Unlock();
  buffer->SetCurrentLength(static_cast<DWORD>(annex_b.size()));

  ComPtr<IMFSample> sample;
  MFCreateSample(&sample);
  sample->AddBuffer(buffer.Get());
  sample->SetSampleTime(0);
  decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
  if (FAILED(decoder->ProcessInput(0, sample.Get(), 0))) {
    return std::nullopt;
  }
  decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);

  MFT_OUTPUT_STREAM_INFO info{};
  decoder->GetOutputStreamInfo(0, &info);
  const bool provides = (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
  for (int attempt = 0; attempt < 64; ++attempt) {
    ComPtr<IMFSample> output_sample;
    ComPtr<IMFMediaBuffer> output_buffer;
    if (!provides) {
      MFCreateSample(&output_sample);
      MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, width * height * 3), &output_buffer);
      output_sample->AddBuffer(output_buffer.Get());
    }
    MFT_OUTPUT_DATA_BUFFER output{};
    output.pSample = output_sample.Get();
    DWORD status = 0;
    const HRESULT result = decoder->ProcessOutput(0, 1, &output, &status);
    if (output.pEvents != nullptr) {
      output.pEvents->Release();
    }
    if (result == MF_E_TRANSFORM_STREAM_CHANGE) {
      for (DWORD index = 0;; ++index) {
        ComPtr<IMFMediaType> candidate;
        if (FAILED(decoder->GetOutputAvailableType(0, index, &candidate))) {
          return std::nullopt;
        }
        GUID subtype{};
        candidate->GetGUID(MF_MT_SUBTYPE, &subtype);
        if (subtype == MFVideoFormat_NV12 &&
            SUCCEEDED(decoder->SetOutputType(0, candidate.Get(), 0))) {
          break;
        }
      }
      decoder->GetOutputStreamInfo(0, &info);
      continue;
    }
    if (result == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(result)) {
      return std::nullopt;
    }

    ComPtr<IMFSample> produced;
    if (output.pSample != nullptr && output.pSample != output_sample.Get()) {
      produced.Attach(output.pSample);
    }
    IMFSample* decoded = produced != nullptr ? produced.Get() : output_sample.Get();
    if (decoded == nullptr) {
      return std::nullopt;
    }

    // The active output type carries the real decoded size, which can be padded.
    ComPtr<IMFMediaType> current;
    std::uint32_t decoded_width = width;
    std::uint32_t decoded_height = height;
    if (SUCCEEDED(decoder->GetOutputCurrentType(0, &current))) {
      UINT32 w = 0;
      UINT32 h = 0;
      if (SUCCEEDED(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
        decoded_width = w;
        decoded_height = h;
      }
    }

    ComPtr<IMFMediaBuffer> contiguous;
    if (FAILED(decoded->ConvertToContiguousBuffer(&contiguous))) {
      return std::nullopt;
    }
    BYTE* pixels = nullptr;
    DWORD length = 0;
    if (FAILED(contiguous->Lock(&pixels, nullptr, &length))) {
      return std::nullopt;
    }
    DecodedFrame frame;
    frame.width = decoded_width;
    frame.height = decoded_height;
    nv12_to_bgra(pixels, decoded_width, decoded_width, decoded_height, frame.bgra);
    contiguous->Unlock();
    return frame;
  }
  return std::nullopt;
}

// Scales the decoded frame and writes it as a JPEG.
[[nodiscard]] bool write_jpeg(const DecodedFrame& frame, const std::filesystem::path& path,
                              const std::uint32_t target_width, std::uint32_t& out_width,
                              std::uint32_t& out_height) {
  ComPtr<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory)))) {
    return false;
  }
  ComPtr<IWICBitmap> bitmap;
  if (FAILED(factory->CreateBitmapFromMemory(
          frame.width, frame.height, GUID_WICPixelFormat32bppBGRA, frame.width * 4,
          static_cast<UINT>(frame.bgra.size()),
          const_cast<BYTE*>(frame.bgra.data()), &bitmap))) {
    return false;
  }

  const std::uint32_t width = std::min(target_width, frame.width);
  const std::uint32_t height = std::max<std::uint32_t>(
      1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(frame.height) * width /
                                    std::max<std::uint32_t>(frame.width, 1)));
  ComPtr<IWICBitmapScaler> scaler;
  if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(bitmap.Get(), width, height, WICBitmapInterpolationModeFant))) {
    return false;
  }

  ComPtr<IWICStream> stream;
  if (FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromFilename(path.wstring().c_str(), GENERIC_WRITE))) {
    return false;
  }
  ComPtr<IWICBitmapEncoder> encoder;
  if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
    return false;
  }
  ComPtr<IWICBitmapFrameEncode> frame_encode;
  ComPtr<IPropertyBag2> properties;
  if (FAILED(encoder->CreateNewFrame(&frame_encode, &properties)) ||
      FAILED(frame_encode->Initialize(properties.Get()))) {
    return false;
  }
  WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
  if (FAILED(frame_encode->SetSize(width, height)) ||
      FAILED(frame_encode->SetPixelFormat(&format)) ||
      FAILED(frame_encode->WriteSource(scaler.Get(), nullptr)) ||
      FAILED(frame_encode->Commit()) || FAILED(encoder->Commit())) {
    return false;
  }
  out_width = width;
  out_height = height;
  return true;
}

[[nodiscard]] ThumbnailResult fail(const ThumbnailError error, std::string detail) {
  return ThumbnailResult{.error = error, .detail = std::move(detail)};
}

}  // namespace

std::string_view to_string(const ThumbnailError error) noexcept {
  switch (error) {
    case ThumbnailError::none:
      return "none";
    case ThumbnailError::read_failed:
      return "read-failed";
    case ThumbnailError::no_keyframe:
      return "no-keyframe";
    case ThumbnailError::decode_failed:
      return "decode-failed";
    case ThumbnailError::encode_failed:
      return "encode-failed";
  }
  return "unknown";
}

ThumbnailResult extract_thumbnail(const ThumbnailRequest& request) {
  const auto contents = read_matroska_file(request.input);
  if (!contents.ok) {
    return fail(ThumbnailError::read_failed, contents.error);
  }
  const auto video = std::ranges::find_if(contents.tracks, [](const ReaderTrack& track) {
    return track.type == 1 && track.codec_id == avc_codec_id;
  });
  if (video == contents.tracks.end() || video->codec_private.empty()) {
    return fail(ThumbnailError::read_failed, "The clip has no H.264 video track.");
  }
  const auto keyframe = std::ranges::find_if(contents.blocks, [&](const ReaderBlock& block) {
    return block.track_number == video->number && block.keyframe;
  });
  if (keyframe == contents.blocks.end()) {
    return fail(ThumbnailError::no_keyframe, "The clip has no keyframe to preview.");
  }

  std::vector<std::byte> annex_b;
  if (!append_parameter_sets(video->codec_private, annex_b) ||
      !append_avcc_as_annex_b(keyframe->payload, annex_b)) {
    return fail(ThumbnailError::decode_failed, "The keyframe could not be prepared for decoding.");
  }

  const MediaFoundationScope scope;
  if (!scope.available()) {
    return fail(ThumbnailError::decode_failed, "Media Foundation is unavailable.");
  }
  const auto frame = decode_keyframe(annex_b, video->pixel_width, video->pixel_height);
  if (!frame.has_value()) {
    return fail(ThumbnailError::decode_failed, "The keyframe could not be decoded.");
  }

  std::uint32_t width = 0;
  std::uint32_t height = 0;
  if (!write_jpeg(*frame, request.output, std::max<std::uint32_t>(request.width, 16), width,
                  height)) {
    return fail(ThumbnailError::encode_failed, "The thumbnail image could not be written.");
  }
  return ThumbnailResult{.succeeded = true,
                         .detail = "Thumbnail written.",
                         .path = request.output,
                         .width = width,
                         .height = height};
}

}  // namespace naddle::media
