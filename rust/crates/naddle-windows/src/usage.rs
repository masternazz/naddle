//! This process's own cost, for `naddle-doctor bench`.

use windows::Win32::Foundation::FILETIME;
use windows::Win32::System::ProcessStatus::{GetProcessMemoryInfo, PROCESS_MEMORY_COUNTERS_EX};
use windows::Win32::System::Threading::{GetCurrentProcess, GetProcessTimes};

#[derive(Clone, Copy, Debug)]
pub struct Usage {
    /// Processor time spent by all threads, user plus kernel.
    pub cpu_seconds: f64,
    /// Highest private (committed) memory so far.
    pub peak_private_bytes: u64,
}

pub fn process_usage() -> Usage {
    let ticks =
        |time: FILETIME| u64::from(time.dwHighDateTime) << 32 | u64::from(time.dwLowDateTime);
    let (mut created, mut exited, mut kernel, mut user) = Default::default();
    let mut memory = PROCESS_MEMORY_COUNTERS_EX::default();
    // SAFETY: the pseudo-handle is always valid and every output points at a live value.
    unsafe {
        let process = GetCurrentProcess();
        let _ = GetProcessTimes(process, &mut created, &mut exited, &mut kernel, &mut user);
        let _ = GetProcessMemoryInfo(
            process,
            (&mut memory as *mut PROCESS_MEMORY_COUNTERS_EX).cast(),
            size_of::<PROCESS_MEMORY_COUNTERS_EX>() as u32,
        );
    }
    Usage {
        cpu_seconds: (ticks(kernel) + ticks(user)) as f64 / 1e7,
        peak_private_bytes: memory.PeakPagefileUsage as u64,
    }
}
