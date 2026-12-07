mod common;
use common::Rig;
use naddle_core::RecorderPhase;
use naddle_core::{HotkeyAction, default_hotkeys};
use naddle_host::HostService;

#[test]
fn default_hotkeys_save_30_60_and_120_seconds_and_toggle_recording() {
    let actions: Vec<_> = default_hotkeys()
        .into_iter()
        .map(|binding| binding.action)
        .collect();
    assert_eq!(
        actions,
        [
            HotkeyAction::SaveReplay { seconds: 30 },
            HotkeyAction::SaveReplay { seconds: 60 },
            HotkeyAction::SaveReplay { seconds: 120 },
            HotkeyAction::ToggleRecording
        ]
    );
}

#[test]
fn hotkeys_drive_the_same_host_as_studio() {
    let rig = Rig::new("hotkeys");
    let mut lifecycle = rig.lifecycle();
    lifecycle.start();
    let host = HostService::new(lifecycle);
    rig.calls();

    host.perform(&HotkeyAction::SaveReplay { seconds: 60 });
    host.perform(&HotkeyAction::Marker);
    host.perform(&HotkeyAction::PauseResume);
    assert_eq!(host.status_now().phase, RecorderPhase::Paused);
    host.perform(&HotkeyAction::PauseResume);

    assert_eq!(
        rig.calls(),
        ["save 60", "marker", "paused=true", "paused=false"]
    );
}
