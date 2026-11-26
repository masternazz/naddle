use naddle_core::{
    AudioPacket, AudioRoute, ReplayBuffer, ReplayError, VideoFrame, continuous_audio,
};
use std::sync::Arc;
use std::time::Duration;

const fn ms(value: u64) -> Duration {
    Duration::from_millis(value)
}

/// Two frames a second, a keyframe on every whole second.
fn frame(start: u64) -> VideoFrame {
    VideoFrame {
        start: ms(start),
        duration: ms(500),
        keyframe: start.is_multiple_of(1_000),
        data: vec![0],
    }
}

fn audio(start: u64) -> AudioPacket {
    AudioPacket {
        route: AudioRoute::Microphone,
        start: ms(start),
        duration: ms(10),
        data: vec![7; 10],
    }
}

fn filled(until: u64) -> ReplayBuffer {
    let mut replay = ReplayBuffer::new(ms(5_000), 2);
    for step in 0..until / 500 {
        replay.push_audio(audio(step * 500));
        replay.push_video(frame(step * 500)).unwrap();
    }
    replay
}

#[test]
fn frames_must_move_forward_in_time() {
    let mut replay = filled(2_000);
    assert_eq!(
        replay.push_video(frame(1_500)),
        Err(ReplayError::OutOfOrder)
    );
    replay.push_video(frame(2_000)).unwrap();
}

#[test]
fn span_grows_with_capture_and_levels_off_at_the_retention() {
    assert_eq!(ReplayBuffer::new(ms(5_000), 2).span(), ms(0));
    assert_eq!(filled(2_000).span(), ms(2_000));
    assert!(filled(60_000).span() <= ms(6_000));
}

#[test]
fn nothing_is_kept_before_the_first_keyframe() {
    let mut replay = ReplayBuffer::new(ms(5_000), 2);
    replay.push_video(frame(500)).unwrap();
    assert_eq!(replay.save_last(ms(1_000)).unwrap_err(), ReplayError::Empty);
}

#[test]
fn old_pictures_are_dropped_in_whole_groups_with_their_audio() {
    let job = filled(10_500).save_last(ms(60_000)).unwrap();
    assert_eq!(job.video[0].start, ms(5_000));
    assert!(job.video[0].keyframe);
    assert_eq!(job.audio[0].start, ms(5_000));
}

#[test]
fn a_save_starts_on_the_keyframe_covering_the_window_and_includes_the_newest_frame() {
    let job = filled(4_500).save_last(ms(1_200)).unwrap();
    assert_eq!(job.zero, ms(3_000));
    assert_eq!(job.video.len(), 3);
    assert_eq!(job.video.last().unwrap().start, ms(4_000));
    assert_eq!(job.audio.len(), 3, "no audio from before the first frame");
}

#[test]
fn saving_does_not_stop_or_change_under_later_capture() {
    let mut replay = filled(1_000);
    let job = replay.save_last(ms(1_000)).unwrap();
    for step in 2..40 {
        replay.push_video(frame(step * 500)).unwrap();
    }
    assert_eq!(job.video.len(), 2);
    assert_eq!(job.video[0].start, ms(0));
}

#[test]
fn the_job_queue_is_bounded() {
    let mut replay = filled(1_000);
    let first = replay.save_last(ms(1_000)).unwrap();
    replay.save_last(ms(1_000)).unwrap();
    assert_eq!(replay.save_last(ms(1_000)).unwrap_err(), ReplayError::Busy);
    replay.finished(first.id);
    replay.save_last(ms(1_000)).unwrap();
}

#[test]
fn audio_clock_jitter_never_overlaps_and_real_gaps_remain() {
    let mut replay = ReplayBuffer::new(ms(5_000), 2);
    replay.push_video(frame(0)).unwrap();
    replay.push_audio(audio(0));
    replay.push_audio(AudioPacket {
        start: ms(10) - Duration::from_nanos(1_000),
        ..audio(0)
    });
    replay.push_audio(audio(500));
    let starts: Vec<_> = replay
        .save_last(ms(1_000))
        .unwrap()
        .audio
        .iter()
        .map(|packet| packet.start)
        .collect();
    assert_eq!(starts, [ms(0), ms(10), ms(500)]);
}

#[test]
fn gaps_become_silence_at_the_right_place() {
    // 1000 bytes a second, so one byte per millisecond.
    let packets = [
        Arc::new(audio(20)),
        Arc::new(audio(30)),
        Arc::new(audio(100)),
    ];
    let pcm = continuous_audio(&packets, AudioRoute::Microphone, ms(0), 1_000, 1);
    assert_eq!(pcm.len(), 110);
    assert!(
        pcm[..20].iter().all(|&b| b == 0),
        "silence before the first"
    );
    assert!(pcm[20..40].iter().all(|&b| b == 7));
    assert!(pcm[40..100].iter().all(|&b| b == 0), "the real gap");
    assert!(pcm[100..].iter().all(|&b| b == 7));
    assert!(continuous_audio(&packets, AudioRoute::System, ms(0), 1_000, 1).is_empty());
}

#[test]
fn mixing_adds_samples_clamps_and_keeps_the_longer_tail() {
    let pcm =
        |samples: &[i16]| -> Vec<u8> { samples.iter().flat_map(|s| s.to_le_bytes()).collect() };
    let mixed = naddle_core::mix_pcm(&[
        pcm(&[100, 30_000, -30_000]),
        pcm(&[-40, 30_000, -30_000, 7]),
    ]);
    assert_eq!(mixed, pcm(&[60, i16::MAX, i16::MIN, 7]));
    assert!(naddle_core::mix_pcm(&[]).is_empty());
}
