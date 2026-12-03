//! Sleeping that command senders can cut short, with a timer that is exact to well under a
//! millisecond.

use std::time::Duration;
use windows::Win32::Foundation::{CloseHandle, HANDLE, WAIT_OBJECT_0};
use windows::Win32::System::Threading::{
    CREATE_EVENT, CreateEventExW, CreateWaitableTimerExW, INFINITE, SetEvent, SetWaitableTimer,
    WaitForMultipleObjects, WaitForSingleObject,
};
use windows::core::PCWSTR;

const HIGH_RESOLUTION: u32 = 0x2;
const TIMER_ALL_ACCESS: u32 = 0x1F_0003;
const EVENT_ALL_ACCESS: u32 = 0x1F_0003;

/// An event the recorder's commands set so its loop stops sleeping.
pub struct Wake(HANDLE);

// SAFETY: an event handle may be set from any thread.
unsafe impl Send for Wake {}
// SAFETY: as above; SetEvent is thread safe.
unsafe impl Sync for Wake {}

impl Wake {
    pub fn new() -> windows::core::Result<Self> {
        // SAFETY: an unnamed auto-reset event with default security.
        unsafe { CreateEventExW(None, PCWSTR::null(), CREATE_EVENT(0), EVENT_ALL_ACCESS).map(Self) }
    }

    /// For APIs that signal an event of their own accord.
    pub fn handle(&self) -> HANDLE {
        self.0
    }

    /// Waits for the event or the timeout; true if it was set.
    pub fn wait(&self, timeout: Duration) -> bool {
        // SAFETY: the handle lives as long as `self`.
        unsafe { WaitForSingleObject(self.0, timeout.as_millis() as u32) == WAIT_OBJECT_0 }
    }

    pub fn set(&self) {
        // SAFETY: the handle lives as long as `self`.
        unsafe {
            let _ = SetEvent(self.0);
        }
    }
}

impl Drop for Wake {
    fn drop(&mut self) {
        // SAFETY: closes the handle this value owns.
        unsafe {
            let _ = CloseHandle(self.0);
        }
    }
}

/// A high-resolution waitable timer (Windows 10 1803 and later), or an ordinary one before that.
pub struct Timer(HANDLE);

impl Timer {
    pub fn new() -> windows::core::Result<Self> {
        // SAFETY: an unnamed timer with default security.
        unsafe {
            CreateWaitableTimerExW(None, PCWSTR::null(), HIGH_RESOLUTION, TIMER_ALL_ACCESS)
                .or_else(|_| CreateWaitableTimerExW(None, PCWSTR::null(), 0, TIMER_ALL_ACCESS))
                .map(Self)
        }
    }

    /// Sleeps for `delay`, or until `wake` is set. Returns at once for a zero delay.
    pub fn sleep(&self, wake: &Wake, delay: Duration) {
        if delay.is_zero() {
            return;
        }
        // Negative means relative, in units of 100 ns.
        let due = -((delay.as_nanos() / 100).max(1) as i64);
        // SAFETY: both handles are alive; the due time is read during the call.
        unsafe {
            if SetWaitableTimer(self.0, &due, 0, None, None, false).is_err() {
                std::thread::sleep(delay);
                return;
            }
            WaitForMultipleObjects(&[self.0, wake.0], false, INFINITE);
        }
    }
}

impl Drop for Timer {
    fn drop(&mut self) {
        // SAFETY: closes the handle this value owns.
        unsafe {
            let _ = CloseHandle(self.0);
        }
    }
}
