use crate::CapabilityError;
use std::sync::OnceLock;
use windows::Win32::System::Com::{COINIT_MULTITHREADED, CoIncrementMTAUsage, CoInitializeEx};

/// Joins this thread to the multithreaded apartment and keeps that apartment for the life of the
/// process. Without the second part it is torn down when the last capture thread exits, while
/// Windows bindings still hold cached factories from it, and the next capture crashes.
pub(crate) fn initialise() -> Result<(), CapabilityError> {
    static KEPT: OnceLock<bool> = OnceLock::new();
    // SAFETY: the usage count is deliberately never released. A thread already in another
    // apartment is reported by the calls that follow.
    let kept = *KEPT.get_or_init(|| unsafe { CoIncrementMTAUsage() }.is_ok());
    // SAFETY: initialisation takes no pointers.
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
    }
    if kept {
        Ok(())
    } else {
        Err(CapabilityError("Windows could not start COM".into()))
    }
}
