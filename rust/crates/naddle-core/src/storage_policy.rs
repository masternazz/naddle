//! Low disk space pauses capture. Nothing is ever deleted to make room.

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StorageDecision {
    Record,
    PauseForStorage,
    StayPausedByUser,
}

/// `storage_paused` is the previous answer, kept when free space cannot be read.
pub fn decide_storage(
    free_bytes: Option<u64>,
    reserve_bytes: u64,
    manually_paused: bool,
    storage_paused: bool,
) -> StorageDecision {
    let low = free_bytes.map_or(storage_paused, |free| free < reserve_bytes);
    if low {
        StorageDecision::PauseForStorage
    } else if manually_paused {
        StorageDecision::StayPausedByUser
    } else {
        StorageDecision::Record
    }
}
