//! A synthetic HEVC recording saves a real HEVC clip. Skipped where no HEVC encoder exists.

use naddle_core::{AudioPlan, AudioSource, VideoCodec};
use naddle_core::{EditOutput, EditRequest, KeepRange, TrackEdit};
use naddle_windows::media_foundation::MediaFoundation;
use naddle_windows::{
    Recorder, RecorderOptions, SourceHandle, export_edit, sound_layout, write_thumbnail,
};
use std::sync::atomic::AtomicBool;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::core::HSTRING;

/// Stored video type and the count and span of its compressed samples, in seconds.
fn inspect(path: &std::path::Path) -> (bool, u32, f64) {
    let _started = MediaFoundation::start().unwrap();
    // SAFETY: the reader lives on this thread; every output pointer is a valid local.
    unsafe {
        let reader = MFCreateSourceReaderFromURL(&HSTRING::from(path), None).unwrap();
        let mut video = None;
        let mut index = 0;
        while let Ok(kind) = reader.GetNativeMediaType(index, 0) {
            if kind.GetGUID(&MF_MT_MAJOR_TYPE).unwrap() == MFMediaType_Video {
                let hevc = kind.GetGUID(&MF_MT_SUBTYPE).unwrap() == MFVideoFormat_HEVC;
                reader.SetCurrentMediaType(index, None, &kind).unwrap();
                video = Some((index, hevc));
            }
            index += 1;
        }
        let (stream, hevc) = video.expect("no video stream");
        let (mut frames, mut last) = (0, 0i64);
        loop {
            let (mut flags, mut time, mut sample) = (0, 0i64, None);
            reader
                .ReadSample(
                    stream,
                    0,
                    None,
                    Some(&mut flags),
                    Some(&mut time),
                    Some(&mut sample),
                )
                .unwrap();
            if sample.is_some() {
                frames += 1;
                last = last.max(time);
            }
            if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                break;
            }
        }
        (hevc, frames, last as f64 / 1e7)
    }
}

#[test]
fn a_recording_made_with_hevc_is_an_hevc_clip_with_the_right_frames() {
    let recorder = Recorder::start(RecorderOptions {
        source: SourceHandle::Synthetic(640, 360),
        frames_per_second: 30,
        bits_per_second: 4_000_000,
        codec: VideoCodec::Hevc,
        retention: Duration::from_secs(10),
        audio: AudioPlan::of(&[("System", AudioSource::Output(None))]),
        synthetic_audio: true,
        voice: Default::default(),
        show_cursor: true,
        rate_control: Default::default(),
        keyframe_seconds: 2,
        adapter_vendor: None,
        force_cpu: false,
        output_height: None,
        start_paused: false,
        replay_folder: None,
        memory_limit_bytes: u64::MAX,
        buffer_notice: None,
        focus_privacy: None,
    });
    let Ok(recorder) = recorder else {
        return;
    };
    if recorder.started.codec != VideoCodec::Hevc {
        // No HEVC encoder here: the recorder said so and made H.264.
        assert!(recorder.audio_notice().unwrap().contains("HEVC"));
        return;
    }
    std::thread::sleep(Duration::from_secs(5));
    let folder = std::env::temp_dir().join(format!("naddle-v3-hevc-{}", std::process::id()));
    std::fs::create_dir_all(&folder).unwrap();
    let path = folder.join("clip.mp4");
    recorder.save(Duration::from_secs(10), &path).unwrap();
    let (hevc, frames, seconds) = inspect(&path);
    assert!(hevc, "the stored video is not HEVC");
    assert!(
        (130..=152).contains(&frames),
        "{frames} frames in 5 s at 30 fps"
    );
    assert!((4.2..=5.2).contains(&seconds), "{seconds} s");
    assert!((f64::from(frames) / seconds - 30.0).abs() < 3.0);

    // Cutting copies the packets, so it needs no decoder.
    let cut = folder.join("cut.mp4");
    let (_, tracks) = sound_layout(&path).unwrap();
    let request = EditRequest {
        keep: vec![KeepRange {
            start: 1.0,
            end: 3.0,
        }],
        tracks: tracks
            .iter()
            .map(|track| TrackEdit {
                volume_percent: track.volume_percent,
                in_mix: track.in_mix,
                muted: false,
                clean_voice: false,
                mono: false,
                balance: 0,
            })
            .collect(),
        output: EditOutput::Copy,
    };
    export_edit(&path, &cut, &request, &|_| {}, &AtomicBool::new(false)).unwrap();
    let (hevc, frames, _) = inspect(&cut);
    assert!(
        hevc && frames > 30,
        "trim gave {frames} frames, hevc {hevc}"
    );
    // A thumbnail needs an HEVC decoder, which Windows may lack: an error is fine, a crash is not.
    let _ = write_thumbnail(&path);
    drop(recorder);
    let _ = std::fs::remove_dir_all(&folder);
}
