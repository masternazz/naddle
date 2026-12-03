use naddle_core::{AudioPacket, AudioRoute, ReplayBuffer, ReplayError, Track, VideoFrame};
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
        data: vec![0].into(),
    }
}

fn audio(start: u64) -> AudioPacket {
    AudioPacket {
        track: Track::Route(AudioRoute::Microphone),
        live: true,
        start: ms(start),
        duration: ms(10),
        data: vec![7; 10].into(),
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
        replay.push_video(frame(1_500)).err(),
        Some(ReplayError::OutOfOrder)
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
    let (job, _) = filled(10_500).save_last(ms(60_000)).unwrap();
    assert_eq!(job.video[0].start, ms(5_000));
    assert!(job.video[0].keyframe);
    assert_eq!(job.audio[0].start, ms(5_000));
}

#[test]
fn a_save_starts_on_the_keyframe_covering_the_window_and_includes_the_newest_frame() {
    let (job, _) = filled(4_500).save_last(ms(1_200)).unwrap();
    assert_eq!(job.zero, ms(3_000));
    assert_eq!(job.video.len(), 3);
    assert_eq!(job.video.last().unwrap().start, ms(4_000));
    assert_eq!(job.audio.len(), 3, "no audio from before the first frame");
}

#[test]
fn saving_does_not_stop_or_change_under_later_capture() {
    let mut replay = filled(1_000);
    let (job, _) = replay.save_last(ms(1_000)).unwrap();
    for step in 2..40 {
        replay.push_video(frame(step * 500)).unwrap();
    }
    assert_eq!(job.video.len(), 2);
    assert_eq!(job.video[0].start, ms(0));
}

#[test]
fn the_job_queue_is_bounded() {
    let mut replay = filled(1_000);
    let (first, _) = replay.save_last(ms(1_000)).unwrap();
    replay.save_last(ms(1_000)).unwrap();
    assert_eq!(replay.save_last(ms(1_000)).unwrap_err(), ReplayError::Busy);
    replay.finished(first.id);
    replay.save_last(ms(1_000)).unwrap();
}

#[test]
fn markers_are_offsets_from_the_clip_start_and_only_inside_the_clip() {
    let mut replay = filled(4_500);
    replay.push_marker(ms(2_000));
    replay.push_marker(ms(3_700));
    let (job, markers) = replay.save_last(ms(1_200)).unwrap();
    assert_eq!(job.zero, ms(3_000));
    assert_eq!(markers, vec![ms(700)]);
}

#[test]
fn markers_leave_the_buffer_with_their_frames() {
    let mut replay = ReplayBuffer::new(ms(5_000), 2);
    replay.push_marker(ms(1_000));
    replay.push_marker(ms(6_000));
    for step in 0..21 {
        replay.push_audio(audio(step * 500));
        replay.push_video(frame(step * 500)).unwrap();
    }
    let (job, markers) = replay.save_last(ms(60_000)).unwrap();
    assert_eq!(job.zero, ms(5_000));
    assert_eq!(
        markers,
        vec![ms(1_000)],
        "the 1 s marker is gone; the 6 s one is 1 s into the clip"
    );
}

#[test]
fn the_byte_limit_drops_whole_groups_but_keeps_the_newest() {
    let big = |start: u64| VideoFrame {
        data: vec![1; 100].into(),
        ..frame(start)
    };
    // Plenty of time retention, so only bytes can evict.
    let mut replay = ReplayBuffer::new(ms(600_000), 2).with_memory_limit(450);
    for step in 0..20 {
        replay.push_video(big(step * 500)).unwrap();
        // One new group's worth over the limit at most.
        assert!(replay.resident_bytes() <= 450 + 200);
    }
    let (job, _) = replay.save_last(ms(600_000)).unwrap();
    assert!(job.video[0].keyframe);
    assert!(job.video.len() >= 2 && job.video.len() < 20);
    // A limit below one group still keeps the last complete group.
    let mut tiny = ReplayBuffer::new(ms(600_000), 2).with_memory_limit(1);
    for step in 0..9 {
        tiny.push_video(big(step * 500)).unwrap();
    }
    let (job, _) = tiny.save_last(ms(600_000)).unwrap();
    assert!(job.video[0].keyframe && job.video.len() >= 2);
}
