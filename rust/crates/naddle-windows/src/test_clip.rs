//! A short real MP4 of synthetic frames, made through the existing encoder and writer. Tests only.

use crate::media_foundation::MediaFoundation;
use crate::mp4::write_mp4;
use crate::software::SoftwareEncoder;
use crate::video::{create_device, create_texture};
use naddle_core::{ClipJob, VideoFrame};
use std::sync::Arc;
use std::time::Duration;
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;

const FRAME: Duration = Duration::from_micros(33_333);

/// Three seconds of black video. Returns false where Windows has no device or encoder.
pub(crate) fn write_synthetic_clip(path: &std::path::Path) -> bool {
    let _media = MediaFoundation::start().unwrap();
    let Ok((device, context)) = create_device() else {
        return false;
    };
    let format = crate::encoder::VideoFormat {
        width: 320,
        height: 240,
        frames_per_second: 30,
        bits_per_second: 4_000_000,
        sequence_header: Vec::new(),
    };
    let Ok(mut encoder) = SoftwareEncoder::new(&device, &context, (320, 240), format) else {
        return false;
    };
    let Ok(picture) = create_texture(&device, 320, 240, DXGI_FORMAT_B8G8R8A8_UNORM) else {
        return false;
    };
    let mut encoded = Vec::new();
    for index in 0..90u32 {
        encoder.submit(&picture, FRAME * index, FRAME).unwrap();
    }
    encoder.poll(&mut encoded);
    let video = encoded
        .into_iter()
        .map(|frame| {
            Arc::new(VideoFrame {
                start: frame.time,
                duration: FRAME,
                keyframe: frame.keyframe,
                data: frame.data,
            })
        })
        .collect();
    let job = ClipJob {
        id: 0,
        zero: Duration::ZERO,
        video,
        audio: Vec::new(),
    };
    let format = encoder.format().unwrap();
    write_mp4(path, &format, &job, &[]).unwrap();
    true
}
