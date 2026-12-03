//! The window in front, as Auto Game sees it. Window titles are never read.

use naddle_core::GameWindow;
use std::path::PathBuf;
use windows::Win32::Foundation::{CloseHandle, HWND, RECT};
use windows::Win32::Graphics::Dwm::{DWMWA_CLOAKED, DwmGetWindowAttribute};
use windows::Win32::Graphics::Gdi::{
    GetMonitorInfoW, MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromWindow,
};
use windows::Win32::System::Threading::{
    GetCurrentProcessId, OpenProcess, PROCESS_NAME_WIN32, PROCESS_QUERY_LIMITED_INFORMATION,
    QueryFullProcessImageNameW,
};
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::WindowsAndMessaging::{
    GWL_EXSTYLE, GetForegroundWindow, GetWindowLongW, GetWindowRect, GetWindowThreadProcessId,
    IsIconic, IsWindowVisible, WS_EX_TOOLWINDOW,
};
use windows::core::PWSTR;

pub(crate) fn is_foreground(window: isize) -> bool {
    // SAFETY: takes no arguments.
    unsafe { GetForegroundWindow() }.0 as isize == window
}

/// `None` for no window, a hidden or tool window, our own process, or one whose program cannot
/// be identified (such as an elevated app).
pub fn foreground() -> Option<GameWindow> {
    // SAFETY: every call accepts any window handle and writes only into the locals given. The
    // thread's DPI setting is restored before returning.
    unsafe {
        let window = GetForegroundWindow();
        if window.is_invalid()
            || !IsWindowVisible(window).as_bool()
            || IsIconic(window).as_bool()
            || GetWindowLongW(window, GWL_EXSTYLE) as u32 & WS_EX_TOOLWINDOW.0 != 0
            || cloaked(window)
        {
            return None;
        }
        let mut process = 0;
        GetWindowThreadProcessId(window, Some(&mut process));
        if process == 0 || process == GetCurrentProcessId() {
            return None;
        }
        let executable = executable(process)?;
        let previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        let fills_monitor = fills_monitor(window);
        SetThreadDpiAwarenessContext(previous);
        Some(GameWindow {
            window: window.0 as isize,
            executable,
            fills_monitor,
        })
    }
}

fn cloaked(window: HWND) -> bool {
    let mut value = 0u32;
    // SAFETY: the attribute is a u32 and its exact size is passed.
    let read = unsafe {
        DwmGetWindowAttribute(
            window,
            DWMWA_CLOAKED,
            (&raw mut value).cast(),
            size_of::<u32>() as u32,
        )
    };
    read.is_ok() && value != 0
}

/// The process and program that own `window` now. Windows reuses handles, so a remembered one
/// must be checked against these before it is captured.
pub fn window_owner(window: isize) -> Option<(u32, PathBuf)> {
    let mut process = 0;
    // SAFETY: any handle value is accepted, and the output is a local.
    unsafe { GetWindowThreadProcessId(HWND(window as *mut _), Some(&mut process)) };
    Some((process, executable(process)?))
}

fn executable(process: u32) -> Option<PathBuf> {
    let mut buffer = [0u16; 1024];
    let mut length = buffer.len() as u32;
    // SAFETY: the buffer length is passed in and the handle is closed after use.
    unsafe {
        let handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, process).ok()?;
        let read = QueryFullProcessImageNameW(
            handle,
            PROCESS_NAME_WIN32,
            PWSTR(buffer.as_mut_ptr()),
            &mut length,
        );
        let _ = CloseHandle(handle);
        read.ok()?;
    }
    Some(String::from_utf16_lossy(&buffer[..length as usize]).into())
}

/// A maximised window stops at the taskbar; a full-screen or borderless game does not.
fn fills_monitor(window: HWND) -> bool {
    let mut area = RECT::default();
    let mut monitor = MONITORINFO {
        cbSize: size_of::<MONITORINFO>() as u32,
        ..Default::default()
    };
    // SAFETY: both outputs are valid and `monitor` declares its size.
    unsafe {
        if GetWindowRect(window, &mut area).is_err()
            || !GetMonitorInfoW(
                MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST),
                &mut monitor,
            )
            .as_bool()
        {
            return false;
        }
    }
    let screen = monitor.rcMonitor;
    area.left <= screen.left
        && area.top <= screen.top
        && area.right >= screen.right
        && area.bottom >= screen.bottom
}
