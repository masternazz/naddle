//! Keeps a program to one window: a second copy shows the first one's window instead of its own.

use crate::{tray::wide, window_owner};
use std::time::{Duration, Instant};
use windows_sys::Win32::Foundation::{CloseHandle, HWND, WAIT_TIMEOUT};
use windows_sys::Win32::System::Threading::{CreateMutexW, WaitForSingleObject};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    FindWindowExW, IsIconic, IsWindowVisible, SW_RESTORE, SetForegroundWindow, ShowWindowAsync,
};

/// How long the first copy gets to open its window. After that it is taken to be stuck, and must
/// not keep the user from opening another.
const PATIENCE: Duration = Duration::from_secs(10);

/// True when another copy of this program is running for this user and its window, of the given
/// class, is now in front: the caller should end. Call it first, on the main thread, which holds
/// the claim to be the only copy for as long as it lives.
pub fn show_running_copy(class: &str) -> bool {
    let user = std::env::var("USERNAME").unwrap_or_default();
    let class_name = wide(class);
    running_copy_shown(&format!(r"Local\{class}-{user}"), PATIENCE, || {
        show_window(&class_name)
    })
}

/// Windows gives the claim up when its holder ends, however that happens, so a copy that is just
/// closing is followed by this one.
fn running_copy_shown(claim: &str, patience: Duration, mut show: impl FnMut() -> bool) -> bool {
    let claim = wide(claim);
    let deadline = Instant::now() + patience;
    // SAFETY: the name is NUL-terminated. A claim that cannot be opened, for instance because it
    // belongs to another user, is null: waiting for it fails and this copy opens as usual. The
    // handle is closed only where this process is about to end.
    unsafe {
        let claim = CreateMutexW(std::ptr::null(), 0, claim.as_ptr());
        let mut wait = 0;
        while WaitForSingleObject(claim, wait) == WAIT_TIMEOUT {
            if show() {
                CloseHandle(claim);
                return true;
            }
            if Instant::now() >= deadline {
                return false;
            }
            wait = 100;
        }
    }
    false
}

/// Brings the window of another copy to the front, if it has one yet. This process was started by
/// the user, so Windows allows it to do that.
fn show_window(class: &[u16]) -> bool {
    let mut window: HWND = std::ptr::null_mut();
    loop {
        // SAFETY: `class` is NUL-terminated, and every call accepts a window that has gone.
        unsafe {
            window = FindWindowExW(
                std::ptr::null_mut(),
                window,
                class.as_ptr(),
                std::ptr::null(),
            );
            if window.is_null() {
                return false;
            }
            if IsWindowVisible(window) == 0 || !runs_this_program(window) {
                continue;
            }
            if IsIconic(window) != 0 {
                // Async: a window that does not answer must not hold this process up.
                ShowWindowAsync(window, SW_RESTORE);
            }
            SetForegroundWindow(window);
            return true;
        }
    }
}

/// Any program can use our class name. A copy in another folder counts: it has the same settings.
fn runs_this_program(window: HWND) -> bool {
    let (Some((_, theirs)), Ok(ours)) = (window_owner(window as isize), std::env::current_exe())
    else {
        return false;
    };
    match (theirs.file_name(), ours.file_name()) {
        (Some(theirs), Some(ours)) => theirs.eq_ignore_ascii_case(ours),
        _ => false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc::channel;

    /// Another copy, as a thread: a claim belongs to the thread that made it.
    fn other_copy(claim: &str, body: impl FnOnce()) {
        let (claim, (ready, started), (end, ended)) =
            (claim.to_string(), channel(), channel::<()>());
        let other = std::thread::spawn(move || {
            assert!(!running_copy_shown(&claim, PATIENCE, || true));
            ready.send(()).unwrap();
            let _ = ended.recv();
        });
        started.recv().unwrap();
        body();
        drop(end);
        other.join().unwrap();
    }

    fn name(test: &str) -> String {
        format!(r"Local\naddle-test-{test}-{}", std::process::id())
    }

    #[test]
    fn a_second_copy_waits_for_the_first_ones_window_and_ends() {
        let claim = name("second");
        other_copy(&claim, || {
            let mut looks = 0;
            // The first copy is still starting up on the first two looks.
            assert!(running_copy_shown(&claim, PATIENCE, || {
                looks += 1;
                looks == 3
            }));
        });
    }

    #[test]
    fn a_first_copy_without_a_window_does_not_block_the_second() {
        let claim = name("stuck");
        other_copy(&claim, || {
            assert!(!running_copy_shown(&claim, Duration::ZERO, || false));
        });
    }

    #[test]
    fn a_copy_that_has_ended_is_followed_by_the_next() {
        let claim = name("ended");
        other_copy(&claim, || {});
        assert!(!running_copy_shown(&claim, PATIENCE, || unreachable!()));
    }

    #[test]
    fn no_window_of_the_class_means_nothing_to_show() {
        assert!(!show_window(&wide("NaddleNoSuchWindowClass")));
    }
}
