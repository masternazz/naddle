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
