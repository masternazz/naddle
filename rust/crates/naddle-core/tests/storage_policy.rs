use naddle_core::StorageDecision::{PauseForStorage, Record, StayPausedByUser};
use naddle_core::decide_storage;

const RESERVE: u64 = 100;

#[test]
fn pauses_below_the_reserve_and_resumes_at_it() {
    assert_eq!(
        decide_storage(Some(99), RESERVE, false, false),
        PauseForStorage
    );
    assert_eq!(decide_storage(Some(100), RESERVE, false, true), Record);
    assert_eq!(decide_storage(Some(500), RESERVE, false, false), Record);
}

#[test]
fn recovery_never_overrides_the_users_pause() {
    assert_eq!(
        decide_storage(Some(500), RESERVE, true, true),
        StayPausedByUser
    );
}

#[test]
fn low_space_is_reported_even_while_the_user_has_paused() {
    assert_eq!(
        decide_storage(Some(1), RESERVE, true, false),
        PauseForStorage
    );
}

#[test]
fn unreadable_free_space_changes_nothing() {
    assert_eq!(decide_storage(None, RESERVE, false, false), Record);
    assert_eq!(decide_storage(None, RESERVE, false, true), PauseForStorage);
    assert_eq!(decide_storage(None, RESERVE, true, false), StayPausedByUser);
}
