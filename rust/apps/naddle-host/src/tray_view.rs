//! What the tray shows for each state of the recorder.

use naddle_core::{HostStatus, HotkeyAction, HotkeyBinding, RecorderPhase};
use naddle_windows::{MenuLine, TrayAction, TrayIcon, TrayView};

/// `source` is the name of what is or was captured: a game, or "Desktop".
pub(crate) fn tray_view(status: &HostStatus, source: &str, hotkeys: &[HotkeyBinding]) -> TrayView {
    let (icon, short) = state(status);
    let state = match (icon, status.recording_seconds) {
        (TrayIcon::Recording, Some(seconds)) => format!("{short} {}", clock(seconds)),
        _ => short.into(),
    };
    let line = match icon {
        TrayIcon::Ready if !source.is_empty() => format!("{state}: {source}"),
        _ => state.clone(),
    };
    TrayView {
        icon,
        state,
        tip: format!("Naddle: {short}"),
        menu: menu(status, line, hotkeys),
        overlay: None,
    }
}

/// Trouble comes first, then the user's own pause, which also holds while waiting for a game.
fn state(status: &HostStatus) -> (TrayIcon, &'static str) {
    match status.phase {
        RecorderPhase::Faulted => (TrayIcon::Attention, "Needs attention"),
        RecorderPhase::StoragePaused => (TrayIcon::Attention, "Paused, the disk is nearly full"),
        _ if status.paused => (TrayIcon::Paused, "Paused"),
        _ if status.recording_seconds.is_some() => (TrayIcon::Recording, "Recording"),
        RecorderPhase::Paused => (TrayIcon::Paused, "Paused"),
        RecorderPhase::Buffering => (TrayIcon::Ready, "Replay ready"),
        RecorderPhase::Saving => (TrayIcon::Ready, "Saving"),
        RecorderPhase::WaitingForGame => (TrayIcon::Idle, "Waiting for a game"),
        RecorderPhase::PrivacyMasking => (TrayIcon::Idle, "Privacy on, the game is not in front"),
        RecorderPhase::Idle => (TrayIcon::Idle, "Nothing is being captured"),
    }
}

fn menu(status: &HostStatus, state: String, hotkeys: &[HotkeyBinding]) -> Vec<MenuLine> {
    let item = |label: &str, action| MenuLine::Item {
        label: label.into(),
        action,
    };
    // With the first key bound to it, unless another program holds that one.
    let run = |label: &str, action: HotkeyAction, possible: bool| {
        let key = hotkeys
            .iter()
            .filter(|binding| binding.action == action)
            .filter_map(|binding| Some(binding.chord().ok()?.to_string()))
            .find(|key| !status.unavailable_hotkeys.contains(key));
        let label = match key {
            Some(key) => format!("{label}\t{key}"),
            None => label.into(),
        };
        item(&label, possible.then_some(TrayAction::Run(action)))
    };

    let mut lengths = Vec::new();
    for binding in hotkeys {
        if let HotkeyAction::SaveReplay { seconds } = binding.action
            && !lengths.contains(&seconds)
        {
            lengths.push(seconds);
        }
    }
    if lengths.is_empty() {
        lengths.push(30);
    }
    let can_save = status.buffered_seconds > 0 && status.phase != RecorderPhase::StoragePaused;
    let recording = status.recording_seconds.is_some();
    let can_record = matches!(
        status.phase,
        RecorderPhase::Buffering | RecorderPhase::PrivacyMasking
    );

    let mut menu = vec![item(&state, None), MenuLine::Separator];
    menu.extend(lengths.into_iter().map(|seconds| {
        let label = format!("Save last {}", length(seconds));
        run(&label, HotkeyAction::SaveReplay { seconds }, can_save)
    }));
    menu.extend([
        MenuLine::Separator,
        run(
            if recording {
                "Stop recording"
            } else {
                "Start recording"
            },
            HotkeyAction::ToggleRecording,
            recording || can_record,
        ),
        run(
            match status.phase {
                _ if status.paused => "Resume",
                RecorderPhase::Faulted => "Try again",
                _ => "Pause",
            },
            HotkeyAction::PauseResume,
            true,
        ),
        MenuLine::Separator,
        item("Open clips folder", Some(TrayAction::OpenClips)),
        item("Open Naddle", Some(TrayAction::OpenStudio)),
        MenuLine::Separator,
        item("Quit Naddle", Some(TrayAction::Quit)),
    ]);
    menu
}

/// Adds "Naddle <version> is available" above "Open Naddle". It opens Naddle too, where the update
/// is installed.
pub(crate) fn with_update(menu: &mut Vec<MenuLine>, version: &str) {
    let open = |line: &MenuLine| {
        matches!(
            line,
            MenuLine::Item {
                action: Some(TrayAction::OpenStudio),
                ..
            }
        )
    };
    let at = menu.iter().position(open).unwrap_or(menu.len());
    menu.insert(
        at,
        MenuLine::Item {
            label: format!("Naddle {version} is available"),
            action: Some(TrayAction::OpenStudio),
        },
    );
}

/// "60 seconds", "2 minutes".
pub(crate) fn length(seconds: u32) -> String {
    match seconds {
        1 => "1 second".into(),
        _ if seconds > 60 && seconds.is_multiple_of(60) => format!("{} minutes", seconds / 60),
        _ => format!("{seconds} seconds"),
    }
}

/// "12:34", "1:02:03".
fn clock(seconds: u32) -> String {
    let (hours, minutes, seconds) = (seconds / 3600, seconds / 60 % 60, seconds % 60);
    if hours > 0 {
        format!("{hours}:{minutes:02}:{seconds:02}")
    } else {
        format!("{minutes}:{seconds:02}")
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::tests::status;
    use naddle_core::default_hotkeys;

    /// The menu as text: greyed lines in brackets, a separator as "-".
    fn lines(view: &TrayView) -> Vec<String> {
        view.menu
            .iter()
            .map(|line| match line {
                MenuLine::Separator => "-".into(),
                MenuLine::Item { label, action } => match action {
                    Some(_) => label.clone(),
                    None => format!("[{label}]"),
                },
            })
            .collect()
    }

    #[test]
    fn each_state_has_its_icon() {
        use RecorderPhase::*;
        let icon = |phase, paused, recording_seconds| {
            let mut status = status(phase, None);
            (status.paused, status.recording_seconds) = (paused, recording_seconds);
            tray_view(&status, "", &[]).icon
        };
        assert_eq!(icon(Buffering, false, None), TrayIcon::Ready);
        assert_eq!(icon(WaitingForGame, false, None), TrayIcon::Idle);
        assert_eq!(icon(PrivacyMasking, false, None), TrayIcon::Idle);
        assert_eq!(icon(Buffering, false, Some(0)), TrayIcon::Recording);
        assert_eq!(icon(PrivacyMasking, false, Some(5)), TrayIcon::Recording);
        // Nothing is captured while paused, whatever else goes on.
        assert_eq!(icon(Paused, true, None), TrayIcon::Paused);
        assert_eq!(icon(Paused, true, Some(5)), TrayIcon::Paused);
        assert_eq!(icon(WaitingForGame, true, None), TrayIcon::Paused);
        assert_eq!(icon(Faulted, true, None), TrayIcon::Attention);
        assert_eq!(icon(StoragePaused, false, Some(5)), TrayIcon::Attention);
    }

    #[test]
    fn a_ready_replay_can_be_saved_with_the_keys_from_the_settings() {
        let mut status = status(RecorderPhase::Buffering, None);
        status.buffered_seconds = 40;
        // Another program holds this one, so it would do nothing.
        status.unavailable_hotkeys = vec!["Ctrl+Shift+F9".into()];
        let mut hotkeys = default_hotkeys();
        hotkeys.push(HotkeyBinding {
            keys: "alt+f5".into(),
            action: HotkeyAction::PauseResume,
        });
        let view = tray_view(&status, "PVP SLOP", &hotkeys);
        assert_eq!(view.tip, "Naddle: Replay ready");
        assert_eq!(view.state, "Replay ready");
        assert_eq!(
            lines(&view),
            [
                "[Replay ready: PVP SLOP]",
                "-",
                "Save last 30 seconds\tCtrl+Shift+F8",
                "Save last 60 seconds",
                "Save last 2 minutes\tCtrl+Shift+F10",
                "-",
                "Start recording",
                "Pause\tAlt+F5",
                "-",
                "Open clips folder",
                "Open Naddle",
                "-",
                "Quit Naddle",
            ]
        );
        let save = HotkeyAction::SaveReplay { seconds: 120 };
        assert!(view.menu.contains(&MenuLine::Item {
            label: "Save last 2 minutes\tCtrl+Shift+F10".into(),
            action: Some(TrayAction::Run(save)),
        }));
    }

    #[test]
    fn what_cannot_be_done_is_grey() {
        let waiting = status(RecorderPhase::WaitingForGame, None);
        let menu = lines(&tray_view(&waiting, "Old game", &[]));
        assert_eq!(menu[0], "[Waiting for a game]");
        assert_eq!(menu[2], "[Save last 30 seconds]");
        assert_eq!(menu[4..6], ["[Start recording]", "Pause"]);
        // A game that has closed can still be saved.
        let mut kept = waiting;
        kept.buffered_seconds = 10;
        assert_eq!(lines(&tray_view(&kept, "", &[]))[2], "Save last 30 seconds");
        // Saving would eat into the reserve.
        kept.phase = RecorderPhase::StoragePaused;
        assert_eq!(
            lines(&tray_view(&kept, "", &[]))[2],
            "[Save last 30 seconds]"
        );
    }

    #[test]
    fn the_menu_offers_the_way_out_of_each_state() {
        let mut now = status(RecorderPhase::Buffering, None);
        now.recording_seconds = Some(754);
        let view = tray_view(&now, "PVP SLOP", &[]);
        // The running time would change the tooltip every second.
        assert_eq!(view.tip, "Naddle: Recording");
        assert_eq!(lines(&view)[0], "[Recording 12:34]");
        assert_eq!(lines(&view)[4..6], ["Stop recording", "Pause"]);
        (now.phase, now.paused) = (RecorderPhase::Paused, true);
        assert_eq!(
            lines(&tray_view(&now, "", &[]))[4..6],
            ["Stop recording", "Resume"]
        );
        let fault = status(RecorderPhase::Faulted, Some("no device"));
        let menu = lines(&tray_view(&fault, "", &[]));
        assert_eq!(
            (menu[0].as_str(), menu[5].as_str()),
            ("[Needs attention]", "Try again")
        );
    }

    #[test]
    fn a_newer_version_is_a_line_that_opens_naddle() {
        let mut view = tray_view(&status(RecorderPhase::Buffering, None), "", &[]);
        with_update(&mut view.menu, "0.5.1-alpha.1");
        let menu = lines(&view);
        assert_eq!(
            menu[menu.len() - 5..],
            [
                "Open clips folder",
                "Naddle 0.5.1-alpha.1 is available",
                "Open Naddle",
                "-",
                "Quit Naddle"
            ]
        );
        assert!(view.menu.contains(&MenuLine::Item {
            label: "Naddle 0.5.1-alpha.1 is available".into(),
            action: Some(TrayAction::OpenStudio),
        }));
    }

    #[test]
    fn times_read_naturally() {
        assert_eq!(
            [60, 90, 1200].map(length),
            ["60 seconds", "90 seconds", "20 minutes"]
        );
        assert_eq!([5, 3723].map(clock), ["0:05", "1:02:03"]);
    }
}
