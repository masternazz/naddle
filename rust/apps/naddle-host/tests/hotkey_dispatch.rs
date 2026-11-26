mod common;
use common::Rig;
use naddle_core::RecorderPhase;
use naddle_host::{HostService, HotkeyAction, default_hotkeys};

#[test]
fn default_hotkeys_save_30_60_and_120_seconds() {
    let actions: Vec<_> = default_hotkeys()
        .iter()
        .map(|(_, action)| *action)
        .collect();
    assert_eq!(
        actions,
        [
            HotkeyAction::Save(30),
            HotkeyAction::Save(60),
            HotkeyAction::Save(120)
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

    host.perform(HotkeyAction::Save(60));
    host.perform(HotkeyAction::Marker);
    host.perform(HotkeyAction::TogglePause);
    assert_eq!(host.status_now().phase, RecorderPhase::Paused);
    host.perform(HotkeyAction::TogglePause);

    assert_eq!(
        rig.calls(),
        ["save 60", "marker", "paused=true", "paused=false"]
    );
}
