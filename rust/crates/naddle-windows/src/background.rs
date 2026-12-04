//! What a program without a window needs when something goes wrong around it.

use std::path::PathBuf;
use windows_sys::Win32::Storage::FileSystem::{FILE_TYPE_PIPE, GetFileType};
use windows_sys::Win32::System::Console::{
    GetStdHandle, STD_ERROR_HANDLE, STD_OUTPUT_HANDLE, SetStdHandle,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{MB_ICONWARNING, MB_OK, MessageBoxW};

/// Stops printing to a pipe. The program at its other end may go away at any time, and the next
/// `println!` would then panic and end the recorder. Files and consoles are kept.
pub fn detach_piped_output() {
    for id in [STD_OUTPUT_HANDLE, STD_ERROR_HANDLE] {
        // SAFETY: asks about this process's own standard handle, which may be null, and replaces
        // it with none. The standard library then discards what is printed.
        unsafe {
            if GetFileType(GetStdHandle(id)) == FILE_TYPE_PIPE {
                SetStdHandle(id, std::ptr::null_mut());
            }
        }
    }
}

/// Shows `text` in a Windows message box and waits for it to be closed.
pub fn show_warning(text: &str) {
    let wide = |text: &str| text.encode_utf16().chain(Some(0)).collect::<Vec<u16>>();
    let (text, title) = (wide(text), wide("Naddle V3"));
    // SAFETY: both strings are NUL-terminated and outlive the call; there is no owner window.
    unsafe {
        MessageBoxW(
            std::ptr::null_mut(),
            text.as_ptr(),
            title.as_ptr(),
            MB_OK | MB_ICONWARNING,
        )
    };
}

/// The Windows folder, so a program is started from there and not found through the search path.
pub fn windows_dir() -> PathBuf {
    std::env::var_os("SystemRoot")
        .map(PathBuf::from)
        .filter(|dir| dir.is_absolute())
        .unwrap_or_else(|| PathBuf::from(r"C:\Windows"))
}
