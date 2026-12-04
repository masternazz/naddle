use naddle_core::{ChannelId, ChannelSet, FocusPrivacy, PrivacyTimeline, ReplayClock, VideoOutput};
use std::time::Duration;

const GAME: ChannelId = ChannelId(0);
const MIC: ChannelId = ChannelId(1);
const CHAT: ChannelId = ChannelId(2);

fn routes() -> ChannelSet {
    ChannelSet::from([GAME, MIC, CHAT])
}

/// Only the microphone is marked as voice.
fn voice() -> ChannelSet {
    ChannelSet::from([MIC])
}

const fn ms(value: u64) -> Duration {
    Duration::from_millis(value)
}

#[test]
fn privacy_mask_keeps_microphone_and_discards_game_routes() {
    let output = FocusPrivacy::MaskVideoKeepMic.apply(&routes(), &voice());
    assert_eq!(output.video, VideoOutput::Black);
    assert_eq!(output.enabled_channels(), [MIC]);
}

#[test]
fn pause_records_nothing_and_continue_changes_nothing() {
    let paused = FocusPrivacy::PauseCapture.apply(&routes(), &voice());
    assert_eq!(paused.video, VideoOutput::None);
    assert!(paused.enabled_channels().is_empty());

    let live = FocusPrivacy::Continue.apply(&routes(), &voice());
    assert_eq!(live.video, VideoOutput::Live);
    assert_eq!(live.enabled_channels().len(), 3);
}

#[test]
fn a_packet_touching_a_protected_moment_is_dropped() {
    let mut timeline = PrivacyTimeline::new(routes(), voice());
    timeline.change(ms(100), Some(FocusPrivacy::MaskVideoKeepMic));
    timeline.change(ms(200), None);

    let allows = |route, start, end| timeline.allows(route, ms(start), ms(end));
    assert!(allows(GAME, 0, 90));
    assert!(!allows(GAME, 95, 105), "straddles the start");
    assert!(!allows(GAME, 120, 130), "inside the mask");
    assert!(!allows(GAME, 195, 205), "straddles the end");
    assert!(allows(GAME, 210, 220));
    assert!(allows(MIC, 120, 130));
    assert!(
        !allows(MIC, 95, 105),
        "a mixed-policy packet is dropped even for a route allowed on both sides"
    );
}

#[test]
fn clip_time_leaves_out_pauses() {
    let mut clock = ReplayClock::new(ms(1_000));
    assert_eq!(clock.map(ms(999)), None, "before the first frame");
    assert_eq!(clock.map(ms(1_500)), Some(ms(500)));
    clock.pause(ms(2_000));
    assert_eq!(clock.map(ms(2_500)), None);
    clock.resume(ms(5_000));
    assert_eq!(clock.map(ms(5_500)), Some(ms(1_500)));
    assert_eq!(clock.map(ms(3_000)), None, "inside the finished pause");
    assert_eq!(clock.map(ms(1_500)), Some(ms(500)));
}

#[test]
fn the_time_a_pc_sleeps_is_not_in_the_clip() {
    let hour = 3_600_000;
    let mut clock = ReplayClock::new(ms(1_000));
    assert!(!clock.awake(ms(1_016)));
    assert!(!clock.awake(ms(3_000)), "a busy moment is not a sleep");
    assert!(clock.awake(ms(3_000 + 8 * hour)));
    assert_eq!(clock.map(ms(hour)), None, "asleep");
    assert_eq!(
        clock.map(ms(2_900)),
        Some(ms(1_900)),
        "late sound from before"
    );
    assert_eq!(clock.map(ms(3_100 + 8 * hour)), Some(ms(2_100)));
    assert!(!clock.awake(ms(3_116 + 8 * hour)));

    // A sleep during the user's own pause is part of that pause, and one right after it is not
    // counted twice.
    let mut clock = ReplayClock::new(ms(0));
    clock.pause(ms(1_000));
    assert!(!clock.awake(ms(hour)));
    clock.resume(ms(hour + 10));
    assert!(clock.awake(ms(2 * hour)));
    assert_eq!(clock.map(ms(2 * hour + 500)), Some(ms(1_500)));
}

#[test]
fn a_clock_paused_from_the_start_begins_at_zero_when_resumed() {
    let mut clock = ReplayClock::new(ms(1_000));
    clock.pause(ms(1_000));
    assert_eq!(clock.map(ms(1_000)), None);
    clock.resume(ms(4_000));
    assert_eq!(clock.map(ms(4_000)), Some(ms(0)));
}

#[test]
fn a_long_session_does_not_grow_the_privacy_history() {
    let mut timeline = PrivacyTimeline::new(routes(), voice());
    for change in 0..100_000 {
        let masked = (change % 2 == 0).then_some(FocusPrivacy::MaskVideoKeepMic);
        timeline.change(ms(change * 10), masked);
    }
    assert!(timeline.remembered() <= 64);
    assert!(timeline.allows(GAME, ms(999_995), ms(999_999)));
}
