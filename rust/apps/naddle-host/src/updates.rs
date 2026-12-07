//! The recorder's daily look for a newer Naddle. It only tells: the update itself is done in
//! Studio. What it remembers is in `update.json` beside the settings.

use crate::RunHistory;
use naddle_core::{UpdateState, newest_known};
use std::path::Path;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

/// The first look, so that it never slows the start.
pub(crate) const FIRST_LOOK: Duration = Duration::from_secs(5 * 60);
/// How often it wakes to see whether a day has passed since the last answer.
pub(crate) const LOOK_AGAIN: Duration = Duration::from_secs(60 * 60);
/// The wait when a clip is being written.
pub(crate) const AFTER_SAVE: Duration = Duration::from_secs(60);

const RUNNING: &str = env!("CARGO_PKG_VERSION");

/// The tray's message for a version announced the first time.
pub(crate) fn message(version: &str) -> String {
    format!("Naddle {version} is available. Open Naddle to update.")
}

/// Asks GitHub if a day has passed since its last answer, else goes by what it knew. Gives the
/// newer version, if there is one, and whether this is the first time it is announced. Blocks for
/// as long as the request takes; a failure is only written to `recorder.log`.
pub(crate) fn look(data: &Path, test_versions: bool) -> Option<(String, bool)> {
    let path = data.join("update.json");
    let mut state = UpdateState::load(&path);
    let before = state.clone();
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |time| time.as_secs());
    let mut asked = None;
    if state.check_due(now) {
        match naddle_windows::update::find_update(RUNNING, test_versions) {
            Ok(found) => {
                state.last_check = Some(now);
                asked = Some(found.map(|release| release.version_text().to_string()));
            }
            Err(error) => RunHistory::new(data.join("recorder.log"))
                .note(&format!("the update check did not work: {error}")),
        }
    }
    // A fresh answer counts; without one, a version announced earlier is still newer.
    let newer = asked.unwrap_or_else(|| {
        newest_known(&state.announced, RUNNING, test_versions).map(String::from)
    });
    let first = newer
        .as_ref()
        .is_some_and(|version| state.announce(version));
    if state != before {
        let _ = state.save(&path);
    }
    newer.map(|version| (version, first))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Without a day gone by, GitHub is not asked and what was announced stays shown.
    #[test]
    fn a_known_update_is_shown_again_without_asking() {
        let data = std::env::temp_dir().join(format!("naddle-updates-{}", std::process::id()));
        std::fs::create_dir_all(&data).unwrap();
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let state = |announced: &[&str]| UpdateState {
            last_check: Some(now),
            announced: announced.iter().map(|v| v.to_string()).collect(),
        };
        state(&[]).save(&data.join("update.json")).unwrap();
        assert_eq!(look(&data, true), None);
        state(&["0.1.0", "99.0.0-alpha.1"])
            .save(&data.join("update.json"))
            .unwrap();
        assert_eq!(look(&data, true), Some(("99.0.0-alpha.1".into(), false)));
        assert_eq!(look(&data, false), None);
        assert!(!data.join("recorder.log").exists());
        std::fs::remove_dir_all(&data).unwrap();
        assert_eq!(
            message("0.5.1"),
            "Naddle 0.5.1 is available. Open Naddle to update."
        );
    }
}
