use naddle_core::{
    AudioRoute, AudioRouteSet, FocusPrivacy, PrivacyTimeline, ReplayClock, VideoOutput,
};
use std::time::Duration;

fn routes() -> AudioRouteSet {
    AudioRouteSet::from([
        AudioRoute::Game,
        AudioRoute::Microphone,
        AudioRoute::VoiceChat,
    ])
}

const fn ms(value: u64) -> Duration {
    Duration::from_millis(value)
}

#[test]
fn privacy_mask_keeps_microphone_and_discards_game_routes() {
    let output = FocusPrivacy::MaskVideoKeepMic.apply(&routes());
    assert_eq!(output.video, VideoOutput::Black);
    assert_eq!(output.enabled_routes(), [AudioRoute::Microphone]);
}

#[test]
fn pause_records_nothing_and_continue_changes_nothing() {
    let paused = FocusPrivacy::PauseCapture.apply(&routes());
    assert_eq!(paused.video, VideoOutput::None);
    assert!(paused.enabled_routes().is_empty());

    let live = FocusPrivacy::Continue.apply(&routes());
    assert_eq!(live.video, VideoOutput::Live);
    assert_eq!(live.enabled_routes().len(), 3);
}

#[test]
fn a_packet_touching_a_protected_moment_is_dropped() {
    let mut timeline = PrivacyTimeline::new(routes());
    timeline.change(ms(100), Some(FocusPrivacy::MaskVideoKeepMic));
    timeline.change(ms(200), None);

    let allows = |route, start, end| timeline.allows(route, ms(start), ms(end));
    assert!(allows(AudioRoute::Game, 0, 90));
    assert!(!allows(AudioRoute::Game, 95, 105), "straddles the start");
    assert!(!allows(AudioRoute::Game, 120, 130), "inside the mask");
    assert!(!allows(AudioRoute::Game, 195, 205), "straddles the end");
    assert!(allows(AudioRoute::Game, 210, 220));
    assert!(allows(AudioRoute::Microphone, 120, 130));
    assert!(
        !allows(AudioRoute::Microphone, 95, 105),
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
fn a_clock_paused_from_the_start_begins_at_zero_when_resumed() {
    let mut clock = ReplayClock::new(ms(1_000));
    clock.pause(ms(1_000));
    assert_eq!(clock.map(ms(1_000)), None);
    clock.resume(ms(4_000));
    assert_eq!(clock.map(ms(4_000)), Some(ms(0)));
}

#[test]
fn a_long_session_does_not_grow_the_privacy_history() {
    let mut timeline = PrivacyTimeline::new(routes());
    for change in 0..100_000 {
        let masked = (change % 2 == 0).then_some(FocusPrivacy::MaskVideoKeepMic);
        timeline.change(ms(change * 10), masked);
    }
    assert!(timeline.remembered() <= 64);
    assert!(timeline.allows(AudioRoute::Game, ms(999_995), ms(999_999)));
}
