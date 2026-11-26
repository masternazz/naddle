use naddle_core::{AudioPacket, AudioRoute, ReplayBuffer, ReplayError, Segment};
use std::time::Duration;

const fn ms(value: u64) -> Duration {
    Duration::from_millis(value)
}

fn segment(start: u64) -> Segment {
    Segment {
        start: ms(start),
        duration: ms(1_000),
        data: vec![0],
    }
}

fn audio(start: u64) -> AudioPacket {
    AudioPacket {
        route: AudioRoute::Microphone,
        start: ms(start),
        duration: ms(10),
        data: vec![0],
    }
}

fn buffer() -> ReplayBuffer {
    ReplayBuffer::new(ms(5_000), 2)
}

#[test]
fn segments_must_move_forward_in_time() {
    let mut replay = buffer();
    replay.push_video(segment(1_000)).unwrap();
    assert_eq!(
        replay.push_video(segment(1_500)),
        Err(ReplayError::OutOfOrder)
    );
    replay.push_video(segment(2_000)).unwrap();
}

#[test]
fn old_segments_and_their_audio_are_dropped() {
    let mut replay = buffer();
    for second in 0..10 {
        replay.push_audio(audio(second * 1_000));
        replay.push_video(segment(second * 1_000)).unwrap();
    }
    let job = replay.save_last(ms(60_000)).unwrap();
    assert_eq!(job.video.first().unwrap().start, ms(5_000));
    assert_eq!(job.audio.first().unwrap().start, ms(5_000));
}

#[test]
fn a_save_starts_on_the_segment_covering_the_window() {
    let mut replay = buffer();
    for second in 0..5 {
        replay.push_video(segment(second * 1_000)).unwrap();
        replay.push_audio(audio(second * 1_000));
    }
    let job = replay.save_last(ms(1_500)).unwrap();
    assert_eq!(job.zero, ms(3_000));
    assert_eq!(job.video.len(), 2);
    assert_eq!(
        job.audio.len(),
        2,
        "no audio from before the first video frame"
    );
}

#[test]
fn saving_does_not_stop_or_change_under_later_capture() {
    let mut replay = buffer();
    replay.push_video(segment(0)).unwrap();
    let job = replay.save_last(ms(1_000)).unwrap();
    for second in 1..20 {
        replay.push_video(segment(second * 1_000)).unwrap();
    }
    assert_eq!(job.video.len(), 1);
    assert_eq!(job.video[0].start, ms(0));
}

#[test]
fn the_job_queue_is_bounded_and_an_empty_buffer_is_an_error() {
    let mut replay = buffer();
    assert_eq!(replay.save_last(ms(1_000)).unwrap_err(), ReplayError::Empty);
    replay.push_video(segment(0)).unwrap();
    let first = replay.save_last(ms(1_000)).unwrap();
    replay.save_last(ms(1_000)).unwrap();
    assert_eq!(replay.save_last(ms(1_000)).unwrap_err(), ReplayError::Busy);
    replay.finished(first.id);
    replay.save_last(ms(1_000)).unwrap();
}

#[test]
fn audio_clock_jitter_never_overlaps_and_real_gaps_remain() {
    let mut replay = buffer();
    replay.push_video(segment(0)).unwrap();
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
