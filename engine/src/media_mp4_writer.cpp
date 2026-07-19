#include <algorithm>
#include <array>
#include <cstdio>
#include <naddle/media/mp4_writer.hpp>
#include <utility>

namespace naddle::media {
namespace {

using Bytes = std::vector<std::byte>;

void put_u8(Bytes& out, const std::uint8_t value) {
  out.push_back(static_cast<std::byte>(value));
}

void put_u16(Bytes& out, const std::uint16_t value) {
  put_u8(out, static_cast<std::uint8_t>(value >> 8));
  put_u8(out, static_cast<std::uint8_t>(value));
}

void put_u32(Bytes& out, const std::uint32_t value) {
  put_u8(out, static_cast<std::uint8_t>(value >> 24));
  put_u8(out, static_cast<std::uint8_t>(value >> 16));
  put_u8(out, static_cast<std::uint8_t>(value >> 8));
  put_u8(out, static_cast<std::uint8_t>(value));
}

void put_fourcc(Bytes& out, const char (&tag)[5]) {
  for (int index = 0; index < 4; ++index) {
    put_u8(out, static_cast<std::uint8_t>(tag[index]));
  }
}

void put_bytes(Bytes& out, const Bytes& value) {
  out.insert(out.end(), value.begin(), value.end());
}

// Wraps payload in a box: 4-byte size, 4-byte type, payload.
[[nodiscard]] Bytes box(const char (&tag)[5], const Bytes& payload) {
  Bytes out;
  put_u32(out, static_cast<std::uint32_t>(payload.size() + 8));
  put_fourcc(out, tag);
  put_bytes(out, payload);
  return out;
}

[[nodiscard]] Bytes full_box(const char (&tag)[5], const std::uint8_t version,
                             const std::uint32_t flags, const Bytes& payload) {
  Bytes body;
  put_u8(body, version);
  put_u8(body, static_cast<std::uint8_t>(flags >> 16));
  put_u8(body, static_cast<std::uint8_t>(flags >> 8));
  put_u8(body, static_cast<std::uint8_t>(flags));
  put_bytes(body, payload);
  return box(tag, body);
}

void put_matrix(Bytes& out) {
  const std::array<std::uint32_t, 9> matrix = {0x0001'0000, 0, 0, 0, 0x0001'0000,
                                               0,           0, 0, 0x4000'0000};
  for (const std::uint32_t value : matrix) {
    put_u32(out, value);
  }
}

[[nodiscard]] std::uint64_t total_bytes(const std::vector<Mp4Sample>& samples) {
  std::uint64_t sum = 0;
  for (const Mp4Sample& sample : samples) {
    sum += sample.data.size();
  }
  return sum;
}

[[nodiscard]] std::uint64_t total_duration(const std::vector<Mp4Sample>& samples) {
  std::uint64_t sum = 0;
  for (const Mp4Sample& sample : samples) {
    sum += sample.duration;
  }
  return sum;
}

// Builds the shared sample-table children from a sample list at a known chunk offset.
[[nodiscard]] Bytes build_stbl(const std::vector<Mp4Sample>& samples,
                               const std::uint64_t chunk_offset, const Bytes& sample_description,
                               const bool video) {
  Bytes stsd_payload;
  put_u32(stsd_payload, 1);
  put_bytes(stsd_payload, sample_description);
  const Bytes stsd = full_box("stsd", 0, 0, stsd_payload);

  // stts as run-length compressed (count, delta) pairs.
  Bytes stts_entries;
  std::uint32_t run_count = 0;
  std::uint32_t run_delta = 0;
  std::uint32_t stts_run_total = 0;
  for (const Mp4Sample& sample : samples) {
    if (run_count != 0 && sample.duration == run_delta) {
      ++run_count;
    } else {
      if (run_count != 0) {
        put_u32(stts_entries, run_count);
        put_u32(stts_entries, run_delta);
        ++stts_run_total;
      }
      run_count = 1;
      run_delta = sample.duration;
    }
  }
  if (run_count != 0) {
    put_u32(stts_entries, run_count);
    put_u32(stts_entries, run_delta);
    ++stts_run_total;
  }
  Bytes stts_payload;
  put_u32(stts_payload, stts_run_total);
  put_bytes(stts_payload, stts_entries);
  const Bytes stts = full_box("stts", 0, 0, stts_payload);

  Bytes stsc_payload;
  put_u32(stsc_payload, 1);
  put_u32(stsc_payload, 1);                                     // first_chunk.
  put_u32(stsc_payload, static_cast<std::uint32_t>(samples.size()));  // samples_per_chunk.
  put_u32(stsc_payload, 1);                                     // sample_description_index.
  const Bytes stsc = full_box("stsc", 0, 0, stsc_payload);

  Bytes stsz_payload;
  put_u32(stsz_payload, 0);  // Variable sample sizes follow.
  put_u32(stsz_payload, static_cast<std::uint32_t>(samples.size()));
  for (const Mp4Sample& sample : samples) {
    put_u32(stsz_payload, static_cast<std::uint32_t>(sample.data.size()));
  }
  const Bytes stsz = full_box("stsz", 0, 0, stsz_payload);

  Bytes stco_payload;
  put_u32(stco_payload, 1);
  put_u32(stco_payload, static_cast<std::uint32_t>(chunk_offset));
  const Bytes stco = full_box("stco", 0, 0, stco_payload);

  Bytes stbl;
  put_bytes(stbl, stsd);
  put_bytes(stbl, stts);
  if (video) {
    // stss lists the 1-based indices of sync samples.
    Bytes sync_entries;
    std::uint32_t sync_count = 0;
    for (std::size_t index = 0; index < samples.size(); ++index) {
      if (samples[index].sync) {
        put_u32(sync_entries, static_cast<std::uint32_t>(index + 1));
        ++sync_count;
      }
    }
    Bytes stss_payload;
    put_u32(stss_payload, sync_count);
    put_bytes(stss_payload, sync_entries);
    put_bytes(stbl, full_box("stss", 0, 0, stss_payload));
  }
  put_bytes(stbl, stsc);
  put_bytes(stbl, stsz);
  put_bytes(stbl, stco);
  return box("stbl", stbl);
}

[[nodiscard]] Bytes build_dinf() {
  const Bytes url = full_box("url ", 0, 1, {});  // Self-contained.
  Bytes dref_payload;
  put_u32(dref_payload, 1);
  put_bytes(dref_payload, url);
  const Bytes dref = full_box("dref", 0, 0, dref_payload);
  return box("dinf", dref);
}

[[nodiscard]] Bytes build_hdlr(const char (&handler)[5], const std::string& name) {
  Bytes payload;
  put_u32(payload, 0);  // pre_defined.
  put_fourcc(payload, handler);
  put_u32(payload, 0);
  put_u32(payload, 0);
  put_u32(payload, 0);
  for (const char character : name) {
    put_u8(payload, static_cast<std::uint8_t>(character));
  }
  put_u8(payload, 0);
  return full_box("hdlr", 0, 0, payload);
}

[[nodiscard]] Bytes build_avc1(const Mp4VideoTrack& video) {
  Bytes entry;
  for (int index = 0; index < 6; ++index) {
    put_u8(entry, 0);  // reserved.
  }
  put_u16(entry, 1);  // data_reference_index.
  put_u16(entry, 0);  // pre_defined.
  put_u16(entry, 0);  // reserved.
  for (int index = 0; index < 3; ++index) {
    put_u32(entry, 0);  // pre_defined.
  }
  put_u16(entry, static_cast<std::uint16_t>(video.width));
  put_u16(entry, static_cast<std::uint16_t>(video.height));
  put_u32(entry, 0x0048'0000);  // horizontal resolution 72 dpi.
  put_u32(entry, 0x0048'0000);  // vertical resolution 72 dpi.
  put_u32(entry, 0);            // reserved.
  put_u16(entry, 1);            // frame_count.
  for (int index = 0; index < 32; ++index) {
    put_u8(entry, 0);  // compressorname.
  }
  put_u16(entry, 0x0018);  // depth.
  put_u16(entry, 0xFFFF);  // pre_defined.
  Bytes avcc;
  put_bytes(avcc, video.avc_decoder_configuration);
  put_bytes(entry, box("avcC", avcc));
  return box("avc1", entry);
}

// Encodes an MPEG-4 descriptor length using the one-byte form (all export descriptors stay small).
void put_descriptor(Bytes& out, const std::uint8_t tag, const Bytes& payload) {
  put_u8(out, tag);
  put_u8(out, static_cast<std::uint8_t>(payload.size()));
  put_bytes(out, payload);
}

[[nodiscard]] Bytes build_esds(const Mp4AudioTrack& audio) {
  Bytes decoder_specific;
  put_descriptor(decoder_specific, 0x05, audio.audio_specific_config);

  Bytes decoder_config;
  put_u8(decoder_config, 0x40);  // Audio ISO/IEC 14496-3 (AAC).
  put_u8(decoder_config, 0x15);  // streamType audio, upstream 0, reserved 1.
  put_u8(decoder_config, 0);     // bufferSizeDB (3 bytes).
  put_u8(decoder_config, 0);
  put_u8(decoder_config, 0);
  put_u32(decoder_config, 0);  // maxBitrate.
  put_u32(decoder_config, 0);  // avgBitrate.
  put_bytes(decoder_config, decoder_specific);

  Bytes es;
  put_u16(es, 0);  // ES_ID.
  put_u8(es, 0);   // flags.
  put_descriptor(es, 0x04, decoder_config);
  Bytes sl;
  put_u8(sl, 0x02);  // Predefined MP4 SL config.
  put_descriptor(es, 0x06, sl);

  Bytes es_descriptor;
  put_descriptor(es_descriptor, 0x03, es);
  return full_box("esds", 0, 0, es_descriptor);
}

[[nodiscard]] Bytes build_mp4a(const Mp4AudioTrack& audio) {
  Bytes entry;
  for (int index = 0; index < 6; ++index) {
    put_u8(entry, 0);
  }
  put_u16(entry, 1);  // data_reference_index.
  put_u32(entry, 0);  // reserved.
  put_u32(entry, 0);  // reserved.
  put_u16(entry, audio.channel_count);
  put_u16(entry, 16);  // sample size.
  put_u16(entry, 0);   // pre_defined.
  put_u16(entry, 0);   // reserved.
  put_u32(entry, audio.sample_rate << 16);
  put_bytes(entry, build_esds(audio));
  return box("mp4a", entry);
}

[[nodiscard]] Bytes build_video_trak(const Mp4VideoTrack& video, const std::uint64_t chunk_offset,
                                     const std::uint32_t movie_timescale) {
  const std::uint64_t track_ticks = total_duration(video.samples);
  const std::uint64_t movie_ticks =
      video.timescale == 0 ? 0 : track_ticks * movie_timescale / video.timescale;

  Bytes tkhd;
  put_u32(tkhd, 0);  // creation.
  put_u32(tkhd, 0);  // modification.
  put_u32(tkhd, 1);  // track_id.
  put_u32(tkhd, 0);  // reserved.
  put_u32(tkhd, static_cast<std::uint32_t>(movie_ticks));
  put_u32(tkhd, 0);
  put_u32(tkhd, 0);
  put_u16(tkhd, 0);  // layer.
  put_u16(tkhd, 0);  // alternate_group.
  put_u16(tkhd, 0);  // volume.
  put_u16(tkhd, 0);  // reserved.
  put_matrix(tkhd);
  put_u32(tkhd, video.width << 16);
  put_u32(tkhd, video.height << 16);

  Bytes mdhd;
  put_u32(mdhd, 0);
  put_u32(mdhd, 0);
  put_u32(mdhd, video.timescale);
  put_u32(mdhd, static_cast<std::uint32_t>(track_ticks));
  put_u16(mdhd, 0x55C4);  // 'und' language.
  put_u16(mdhd, 0);

  Bytes vmhd_payload;
  put_u16(vmhd_payload, 0);  // graphics mode.
  put_u16(vmhd_payload, 0);
  put_u16(vmhd_payload, 0);
  put_u16(vmhd_payload, 0);

  Bytes minf;
  put_bytes(minf, full_box("vmhd", 0, 1, vmhd_payload));
  put_bytes(minf, build_dinf());
  put_bytes(minf, build_stbl(video.samples, chunk_offset, build_avc1(video), true));

  Bytes mdia;
  put_bytes(mdia, full_box("mdhd", 0, 0, mdhd));
  put_bytes(mdia, build_hdlr("vide", "Naddle Video"));
  put_bytes(mdia, box("minf", minf));

  Bytes trak;
  put_bytes(trak, full_box("tkhd", 0, 7, tkhd));
  put_bytes(trak, box("mdia", mdia));
  return box("trak", trak);
}

[[nodiscard]] Bytes build_audio_trak(const Mp4AudioTrack& audio, const std::uint64_t chunk_offset,
                                     const std::uint32_t movie_timescale,
                                     const std::uint32_t track_id) {
  const std::uint64_t track_ticks = total_duration(audio.samples);
  const std::uint64_t movie_ticks =
      audio.timescale == 0 ? 0 : track_ticks * movie_timescale / audio.timescale;

  Bytes tkhd;
  put_u32(tkhd, 0);
  put_u32(tkhd, 0);
  put_u32(tkhd, track_id);
  put_u32(tkhd, 0);
  put_u32(tkhd, static_cast<std::uint32_t>(movie_ticks));
  put_u32(tkhd, 0);
  put_u32(tkhd, 0);
  put_u16(tkhd, 0);
  put_u16(tkhd, 1);       // alternate_group.
  put_u16(tkhd, 0x0100);  // full volume.
  put_u16(tkhd, 0);
  put_matrix(tkhd);
  put_u32(tkhd, 0);
  put_u32(tkhd, 0);

  Bytes mdhd;
  put_u32(mdhd, 0);
  put_u32(mdhd, 0);
  put_u32(mdhd, audio.timescale);
  put_u32(mdhd, static_cast<std::uint32_t>(track_ticks));
  put_u16(mdhd, 0x55C4);
  put_u16(mdhd, 0);

  Bytes smhd_payload;
  put_u16(smhd_payload, 0);  // balance.
  put_u16(smhd_payload, 0);

  Bytes minf;
  put_bytes(minf, full_box("smhd", 0, 0, smhd_payload));
  put_bytes(minf, build_dinf());
  put_bytes(minf, build_stbl(audio.samples, chunk_offset, build_mp4a(audio), false));

  Bytes mdia;
  put_bytes(mdia, full_box("mdhd", 0, 0, mdhd));
  put_bytes(mdia, build_hdlr("soun", "Naddle Audio"));
  put_bytes(mdia, box("minf", minf));

  Bytes trak;
  put_bytes(trak, full_box("tkhd", 0, 7, tkhd));
  put_bytes(trak, box("mdia", mdia));
  return box("trak", trak);
}

}  // namespace

std::vector<std::byte> build_mp4(const Mp4VideoTrack& video,
                                 const std::optional<Mp4AudioTrack>& audio) {
  if (video.samples.empty() || video.avc_decoder_configuration.empty()) {
    return {};
  }
  constexpr std::uint32_t movie_timescale = 1'000;

  Bytes ftyp_payload;
  put_fourcc(ftyp_payload, "isom");
  put_u32(ftyp_payload, 0x0000'0200);
  put_fourcc(ftyp_payload, "isom");
  put_fourcc(ftyp_payload, "iso2");
  put_fourcc(ftyp_payload, "avc1");
  put_fourcc(ftyp_payload, "mp41");
  const Bytes ftyp = box("ftyp", ftyp_payload);

  // Sample data goes into mdat directly after ftyp, so chunk offsets are known before moov exists.
  const std::uint64_t mdat_content_offset = ftyp.size() + 8;
  const std::uint64_t video_bytes = total_bytes(video.samples);

  Bytes mdat_content;
  for (const Mp4Sample& sample : video.samples) {
    put_bytes(mdat_content, sample.data);
  }
  if (audio.has_value()) {
    for (const Mp4Sample& sample : audio->samples) {
      put_bytes(mdat_content, sample.data);
    }
  }
  const Bytes mdat = box("mdat", mdat_content);

  const std::uint64_t video_track_ticks = total_duration(video.samples);
  std::uint64_t movie_ticks =
      video.timescale == 0 ? 0 : video_track_ticks * movie_timescale / video.timescale;
  if (audio.has_value() && audio->timescale != 0) {
    const std::uint64_t audio_movie_ticks =
        total_duration(audio->samples) * movie_timescale / audio->timescale;
    movie_ticks = std::max(movie_ticks, audio_movie_ticks);
  }

  Bytes mvhd;
  put_u32(mvhd, 0);
  put_u32(mvhd, 0);
  put_u32(mvhd, movie_timescale);
  put_u32(mvhd, static_cast<std::uint32_t>(movie_ticks));
  put_u32(mvhd, 0x0001'0000);  // rate 1.0.
  put_u16(mvhd, 0x0100);       // volume 1.0.
  put_u16(mvhd, 0);
  put_u32(mvhd, 0);
  put_u32(mvhd, 0);
  put_matrix(mvhd);
  for (int index = 0; index < 6; ++index) {
    put_u32(mvhd, 0);  // pre_defined.
  }
  put_u32(mvhd, audio.has_value() ? 3 : 2);  // next_track_id.

  Bytes moov;
  put_bytes(moov, full_box("mvhd", 0, 0, mvhd));
  put_bytes(moov, build_video_trak(video, mdat_content_offset, movie_timescale));
  if (audio.has_value()) {
    put_bytes(moov, build_audio_trak(*audio, mdat_content_offset + video_bytes, movie_timescale, 2));
  }
  const Bytes moov_box = box("moov", moov);

  Bytes file;
  file.reserve(ftyp.size() + mdat.size() + moov_box.size());
  put_bytes(file, ftyp);
  put_bytes(file, mdat);
  put_bytes(file, moov_box);
  return file;
}

bool write_mp4_file(const std::filesystem::path& path, const Mp4VideoTrack& video,
                    const std::optional<Mp4AudioTrack>& audio, std::string& error) {
  const auto bytes = build_mp4(video, audio);
  if (bytes.empty()) {
    error = "The MP4 writer received no video samples.";
    return false;
  }
  std::FILE* file = nullptr;
  if (_wfopen_s(&file, path.wstring().c_str(), L"wb") != 0 || file == nullptr) {
    error = "The MP4 output file could not be created.";
    return false;
  }
  const std::size_t written = std::fwrite(bytes.data(), 1, bytes.size(), file);
  std::fclose(file);
  if (written != bytes.size()) {
    error = "The MP4 output file could not be fully written.";
    return false;
  }
  return true;
}

}  // namespace naddle::media
