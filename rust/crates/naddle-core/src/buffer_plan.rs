//! Where the replay's packets live: memory, or files on disk.

use crate::BufferStorage;

const MIB: u64 = 1 << 20;
/// The most memory Auto uses for a whole replay, and the most any buffer holds when the disk
/// cannot be relied on.
const AUTO_MEMORY_LIMIT: u64 = 512 * MIB;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BufferKind {
    Memory,
    Disk,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct BufferPlan {
    pub kind: BufferKind,
    /// The most packet bytes the buffer keeps in memory; older pictures go beyond it.
    pub memory_limit_bytes: u64,
    /// Said to the user when the choice is not what they asked for.
    pub notice: Option<&'static str>,
}

/// `estimate_bytes` is the size of a full replay. `free_disk_bytes_after_reserve` is what the
/// drive has left once the clip reserve is kept back.
pub fn plan_buffer(
    setting: BufferStorage,
    estimate_bytes: u64,
    installed_memory: u64,
    free_disk_bytes_after_reserve: u64,
) -> BufferPlan {
    let bounded = AUTO_MEMORY_LIMIT.min(installed_memory / 8).max(64 * MIB);
    let small = estimate_bytes <= AUTO_MEMORY_LIMIT && estimate_bytes <= installed_memory / 8;
    let disk = match setting {
        BufferStorage::Memory => false,
        BufferStorage::Disk => true,
        BufferStorage::Auto => !small,
    };
    if !disk {
        // Variable bitrate overshoots its average, so there is headroom.
        return BufferPlan {
            kind: BufferKind::Memory,
            memory_limit_bytes: estimate_bytes + estimate_bytes / 2 + 16 * MIB,
            notice: None,
        };
    }
    if free_disk_bytes_after_reserve < estimate_bytes {
        return BufferPlan {
            kind: BufferKind::Memory,
            memory_limit_bytes: bounded,
            notice: Some(
                "The replay is kept in memory and may be shorter: the drive has too little free space.",
            ),
        };
    }
    // Memory then only holds what waits for the disk, unless the disk fails.
    BufferPlan {
        kind: BufferKind::Disk,
        memory_limit_bytes: bounded,
        notice: None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const GIB: u64 = 1 << 30;

    fn kind(setting: BufferStorage, estimate: u64, memory: u64, free: u64) -> BufferKind {
        plan_buffer(setting, estimate, memory, free).kind
    }

    #[test]
    fn auto_uses_memory_for_a_small_replay() {
        assert_eq!(
            kind(BufferStorage::Auto, 512 << 20, 32 * GIB, 0),
            BufferKind::Memory
        );
        assert_eq!(
            kind(BufferStorage::Auto, 400 << 20, 8 * GIB, 100 * GIB),
            BufferKind::Memory
        );
    }

    #[test]
    fn auto_uses_disk_when_the_replay_is_big_or_memory_is_small() {
        assert_eq!(
            kind(BufferStorage::Auto, 513 << 20, 64 * GIB, 100 * GIB),
            BufferKind::Disk
        );
        assert_eq!(
            kind(BufferStorage::Auto, 600 << 20, 4 * GIB, 100 * GIB),
            BufferKind::Disk
        );
    }

    #[test]
    fn the_choice_overrides_auto() {
        assert_eq!(
            kind(BufferStorage::Disk, 1 << 20, 64 * GIB, GIB),
            BufferKind::Disk
        );
        assert_eq!(
            kind(BufferStorage::Memory, 3 * GIB, 8 * GIB, 100 * GIB),
            BufferKind::Memory
        );
    }

    #[test]
    fn a_full_drive_refuses_disk_and_says_so() {
        let plan = plan_buffer(BufferStorage::Disk, 3 * GIB, 16 * GIB, 2 * GIB);
        assert_eq!(plan.kind, BufferKind::Memory);
        assert!(plan.notice.is_some());
        // Bounded: the smaller of 512 MB and an eighth of memory.
        assert_eq!(plan.memory_limit_bytes, 512 << 20);
        let small = plan_buffer(BufferStorage::Auto, 3 * GIB, 2 * GIB, 0);
        assert_eq!(small.memory_limit_bytes, 256 << 20);
    }

    #[test]
    fn memory_has_headroom_over_the_estimate() {
        let plan = plan_buffer(BufferStorage::Memory, 100 << 20, 16 * GIB, 0);
        assert!(plan.memory_limit_bytes > 150 << 20);
        assert_eq!(plan.notice, None);
    }
}
