//! A short real MP4 of synthetic frames, made through the existing encoder and writer. Tests only.

use crate::aac::AudioPipeline;
use crate::media_foundation::MediaFoundation;
use crate::mp4::write_mp4;
use crate::software::SoftwareEncoder;
use crate::video::{create_device, create_texture};
use naddle_core::{ChannelId, ChannelMix, ClipJob, Track, VideoFrame};
use std::sync::Arc;
use std::time::Duration;
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;

const FRAME: Duration = Duration::from_micros(33_333);

/// Not a multiple of 16, so decoders pad it.
pub(crate) const SIZE: (u32, u32) = (320, 232);

/// Three seconds of a picture that is white above and black below. Returns false where Windows has no device or encoder.
pub(crate) fn write_synthetic_clip(path: &std::path::Path) -> bool {
    let _media = MediaFoundation::start().unwrap();
    let Ok((device, context)) = create_device() else {
        return false;
    };
    let format = crate::encoder::VideoFormat {
        width: SIZE.0,
        height: SIZE.1,
        frames_per_second: 30,
        bits_per_second: 4_000_000,
        codec: naddle_core::VideoCodec::H264,
        tuning: Default::default(),
        sequence_header: Vec::new(),
    };
    let Ok(mut encoder) = SoftwareEncoder::new(&device, &context, SIZE, format) else {
        return false;
    };
    let Ok(picture) = create_texture(&device, SIZE.0, SIZE.1, DXGI_FORMAT_B8G8R8A8_UNORM) else {
        return false;
    };
    let mut pixels = vec![0u8; (SIZE.0 * SIZE.1 * 4) as usize];
    let half = pixels.len() / 2;
    pixels[..half].fill(255);
    // SAFETY: the data covers the whole texture at the given row pitch.
    unsafe {
        context.UpdateSubresource(&picture, 0, None, pixels.as_ptr().cast(), SIZE.0 * 4, 0);
    }
    let mut encoded = Vec::new();
    for index in 0..90u32 {
        encoder
            .submit(Some(&picture), FRAME * index, FRAME)
            .unwrap();
    }
    encoder.poll(&mut encoded);
    let video = encoded
        .into_iter()
        .map(|frame| {
            Arc::new(VideoFrame {
                start: frame.time,
                duration: FRAME,
                keyframe: frame.keyframe,
                data: frame.data.into(),
            })
        })
        .collect();
    // Two sources with sound, so the clip has their mix as well: three audio tracks.
    let routes = [ChannelId(0), ChannelId(1)];
    let (mut audio, mut audio_config) = (Vec::new(), Vec::new());
    if let Ok(mut pipeline) = AudioPipeline::new(&[ChannelMix::default(); 2]) {
        audio_config = pipeline.user_data.clone();
        for piece in 0..300u64 {
            let start = Duration::from_millis(piece * 10);
            for route in routes {
                pipeline.push(route, start, &[3_000; 960]);
            }
            let packets = pipeline.advance(start + Duration::from_millis(30)).unwrap();
            audio.extend(packets.into_iter().map(Arc::new));
        }
    }
    let job = ClipJob {
        id: 0,
        zero: Duration::ZERO,
        video,
        audio,
    };
    let format = encoder.format().unwrap();
    let tracks = [
        Track::Mix,
        Track::Channel(routes[0]),
        Track::Channel(routes[1]),
    ];
    let tracks: &[Track] = if audio_config.is_empty() {
        &[]
    } else {
        &tracks
    };
    write_mp4(path, &format, &audio_config, &job, tracks).unwrap();
    true
}

/// What the generated picture shows when no flash is on it.
#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum Look {
    Black,
    /// Red, green and blue thirds, left to right, in the top half, black below: to tell where
    /// a crop landed and which way up the picture is.
    Bands,
    /// New noise every frame: the hardest picture to compress.
    Noise,
}

/// A clip of `seconds` at 30 frames a second that is black except for one white frame at each
/// time in `flashes` (multiples of 1/30). Each channel is stereo samples, `seconds * 96_000` of
/// them. Two or more channels get a mix first, as a real clip does. Returns false where Windows
/// has no device or encoder.
pub(crate) fn write_clip(
    path: &std::path::Path,
    seconds: u32,
    flashes: &[f64],
    channels: &[Vec<i16>],
) -> bool {
    write_clip_as(path, seconds, flashes, channels, Look::Black)
}

pub(crate) fn write_clip_as(
    path: &std::path::Path,
    seconds: u32,
    flashes: &[f64],
    channels: &[Vec<i16>],
    look: Look,
) -> bool {
    let _media = MediaFoundation::start().unwrap();
    let Ok((device, context)) = create_device() else {
        return false;
    };
    let format = crate::encoder::VideoFormat {
        width: SIZE.0,
        height: SIZE.1,
        frames_per_second: 30,
        bits_per_second: 4_000_000,
        codec: naddle_core::VideoCodec::H264,
        tuning: Default::default(),
        sequence_header: Vec::new(),
    };
    let Ok(mut encoder) = SoftwareEncoder::new(&device, &context, SIZE, format) else {
        return false;
    };
    let Ok(texture) = create_texture(&device, SIZE.0, SIZE.1, DXGI_FORMAT_B8G8R8A8_UNORM) else {
        return false;
    };
    let fill = |pixels: &[u8]| {
        // SAFETY: the data covers the whole texture at the given row pitch.
        unsafe {
            context.UpdateSubresource(&texture, 0, None, pixels.as_ptr().cast(), SIZE.0 * 4, 0);
        }
    };
    let (w, h) = (SIZE.0 as usize, SIZE.1 as usize);
    let white = vec![255u8; w * h * 4];
    let background: Vec<u8> = match look {
        Look::Bands => (0..w * h)
            .flat_map(|n| match (n % w) * 3 / w {
                _ if n / w >= h / 2 => [0, 0, 0, 255],
                0 => [0, 0, 255, 255],
                1 => [0, 255, 0, 255],
                _ => [255, 0, 0, 255],
            })
            .collect(),
        _ => vec![0u8; w * h * 4],
    };
    let flash: Vec<u32> = flashes.iter().map(|t| (t * 30.0).round() as u32).collect();
    let mut noise = vec![0u8; w * h * 4];
    let mut state = 0x9E37_79B9_7F4A_7C15u64;
    for index in 0..seconds * 30 {
        if flash.contains(&index) {
            fill(&white);
        } else if look == Look::Noise {
            for chunk in noise.chunks_exact_mut(8) {
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
                chunk.copy_from_slice(&state.to_le_bytes());
            }
            fill(&noise);
        } else {
            fill(&background);
        }
        encoder
            .submit(Some(&texture), FRAME * index, FRAME)
            .unwrap();
    }
    let mut encoded = Vec::new();
    encoder.poll(&mut encoded);
    let format = encoder.format().unwrap();
    write_file(path, seconds, FRAME, encoded, &format, channels)
}

/// A long clip of moving blocks at any size and rate, encoded on the graphics card (or the
/// processor), for speed tests. One tone track. Returns false where Windows cannot.
pub(crate) fn write_big_clip(
    path: &std::path::Path,
    seconds: u32,
    size: (u32, u32),
    fps: u32,
    graphics: bool,
    codec: naddle_core::VideoCodec,
) -> bool {
    use crate::recorder::Video;
    let _media = MediaFoundation::start().unwrap();
    let Ok((device, context)) = create_device() else {
        return false;
    };
    let format = crate::encoder::VideoFormat {
        width: size.0,
        height: size.1,
        frames_per_second: fps,
        bits_per_second: 20_000_000,
        codec,
        tuning: Default::default(),
        sequence_header: Vec::new(),
    };
    let Ok(mut video) = Video::open(&device, &context, size, format, !graphics) else {
        return false;
    };
    // A few different pictures of coloured blocks, shown in turn.
    let mut state = 12345u64;
    let mut pictures = Vec::new();
    for _ in 0..8 {
        let Ok(texture) = create_texture(&device, size.0, size.1, DXGI_FORMAT_B8G8R8A8_UNORM)
        else {
            return false;
        };
        let (w, h) = (size.0 as usize, size.1 as usize);
        let mut pixels = vec![255u8; w * h * 4];
        for block in 0..(w / 64) * (h / 64) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            let colour = state.to_le_bytes();
            for y in 0..64 {
                for x in 0..64 {
                    let at = (((block / (w / 64)) * 64 + y) * w + (block % (w / 64)) * 64 + x) * 4;
                    pixels[at..at + 3].copy_from_slice(&colour[..3]);
                }
            }
        }
        // SAFETY: the data covers the whole texture at the given row pitch.
        unsafe {
            context.UpdateSubresource(&texture, 0, None, pixels.as_ptr().cast(), size.0 * 4, 0);
        }
        pictures.push(texture);
    }
    let frame = Duration::from_nanos(1_000_000_000 / u64::from(fps));
    let mut encoded = Vec::new();
    for index in 0..seconds * fps {
        while !video.ready() {
            video.poll(&mut encoded).unwrap();
            std::thread::sleep(Duration::from_millis(1));
        }
        let picture = &pictures[(index / 10) as usize % pictures.len()];
        video.submit(Some(picture), frame * index, frame).unwrap();
        video.poll(&mut encoded).unwrap();
    }
    video.finish(&mut encoded).unwrap();
    let format = video.format().unwrap();
    let tone: Vec<i16> = (0..seconds as usize * 48_000)
        .flat_map(|n| {
            let v = ((n as f32 * 440.0 * std::f32::consts::TAU / 48_000.0).sin() * 8_000.0) as i16;
            [v, v]
        })
        .collect();
    write_file(path, seconds, frame, encoded, &format, &[tone])
}

fn write_file(
    path: &std::path::Path,
    seconds: u32,
    frame: Duration,
    encoded: Vec<crate::encoder::EncodedFrame>,
    format: &crate::encoder::VideoFormat,
    channels: &[Vec<i16>],
) -> bool {
    let video = encoded
        .into_iter()
        .map(|frame_data| {
            Arc::new(VideoFrame {
                start: frame_data.time,
                duration: frame,
                keyframe: frame_data.keyframe,
                data: frame_data.data.into(),
            })
        })
        .collect();
    let ids: Vec<ChannelId> = (0..channels.len()).map(|n| ChannelId(n as u8)).collect();
    let Ok(mut pipeline) = AudioPipeline::new(&vec![ChannelMix::default(); channels.len()]) else {
        return false;
    };
    let mut audio = Vec::new();
    for piece in 0..u64::from(seconds) * 100 {
        let start = Duration::from_millis(piece * 10);
        for (id, pcm) in ids.iter().zip(channels) {
            pipeline.push(*id, start, &pcm[piece as usize * 960..][..960]);
        }
        let packets = pipeline.advance(start + Duration::from_millis(30)).unwrap();
        audio.extend(packets.into_iter().map(Arc::new));
    }
    let end = Duration::from_secs(u64::from(seconds) + 1);
    audio.extend(pipeline.advance(end).unwrap().into_iter().map(Arc::new));
    let job = ClipJob {
        id: 0,
        zero: Duration::ZERO,
        video,
        audio,
    };
    let mut tracks: Vec<Track> = ids.iter().map(|&id| Track::Channel(id)).collect();
    if channels.len() > 1 {
        tracks.insert(0, Track::Mix);
    }
    write_mp4(path, format, &pipeline.user_data, &job, &tracks).unwrap();
    true
}
