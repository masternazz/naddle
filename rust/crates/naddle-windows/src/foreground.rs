//! The window in front, as Auto Game sees it. Window titles are never read.

use naddle_core::GameWindow;
use std::path::PathBuf;
use std::sync::{Mutex, MutexGuard};
use std::time::{Duration, Instant};
use windows::Win32::Foundation::{CloseHandle, HWND, LPARAM, RECT};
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
    EnumWindows, GWL_EXSTYLE, GWL_STYLE, GetForegroundWindow, GetWindowLongW, GetWindowRect,
    GetWindowTextLengthW, GetWindowThreadProcessId, IsIconic, IsWindowVisible, IsZoomed,
    WS_CAPTION, WS_EX_TOOLWINDOW,
};
use windows::core::{BOOL, PWSTR};

/// While the focus goes from one window to the other, Windows may say that none is in front.
const HANDOVER: Duration = Duration::from_secs(1);

/// The overlay's panel and the game it was opened over. The game counts as in front while the
/// panel is. No other window gets this exception, and no other game.
struct Panel {
    /// 0 while it is closed.
    window: isize,
    game: isize,
    /// The focus is on its way to the panel, or back.
    handover: Option<Instant>,
}

static PANEL: Mutex<Panel> = Mutex::new(Panel {
    window: 0,
    game: 0,
    handover: None,
});

fn panel() -> MutexGuard<'static, Panel> {
    PANEL
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
}

/// Called before the panel comes to the front.
pub(crate) fn panel_opens(window: isize, game: isize) {
    *panel() = Panel {
        window,
        game,
        handover: Some(Instant::now() + HANDOVER),
    };
}

/// Called before the game gets the focus back.
pub(crate) fn panel_closes() {
    let mut panel = panel();
    panel.window = 0;
    panel.handover = Some(Instant::now() + HANDOVER);
}

impl Panel {
    /// Whether `front`, the window in front or 0, only stands in for `window`.
    fn stands_in(&self, front: isize, window: isize, now: Instant) -> bool {
        let passing = front == 0 && self.handover.is_some_and(|until| now < until);
        window == self.game && (passing || (front != 0 && front == self.window))
    }
}

pub(crate) fn is_foreground(window: isize) -> bool {
    // SAFETY: takes no arguments.
    let front = unsafe { GetForegroundWindow() }.0 as isize;
    front == window || panel().stands_in(front, window, Instant::now())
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
            known_game: crate::game_library::is_known_game(&executable),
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

/// The programs with a window open on the desktop, as file names such as `game.exe`: sorted, each once, without
/// Naddle's own. For picking a game in Settings. Windows only lists the windows and says which program owns each;
/// titles are never read and no process is opened beyond asking for its file name.
pub fn running_programs() -> Vec<String> {
    unsafe extern "system" fn each(window: HWND, found: LPARAM) -> BOOL {
        // SAFETY: `found` is the vector below, alive for the whole EnumWindows call.
        unsafe {
            if IsWindowVisible(window).as_bool()
                && GetWindowTextLengthW(window) > 0
                && GetWindowLongW(window, GWL_EXSTYLE) as u32 & WS_EX_TOOLWINDOW.0 == 0
                && !cloaked(window)
                && let Some((_, program)) = window_owner(window.0 as isize)
            {
                (*(found.0 as *mut Vec<PathBuf>)).push(program);
            }
        }
        true.into()
    }
    let mut found: Vec<PathBuf> = Vec::new();
    // SAFETY: the callback only uses the pointer during this call.
    let _ = unsafe { EnumWindows(Some(each), LPARAM(&raw mut found as isize)) };
    crate::wasapi::program_names(found)
}

/// The process and program that own `window` now. Windows reuses handles, so a remembered one
/// must be checked against these before it is captured.
pub fn window_owner(window: isize) -> Option<(u32, PathBuf)> {
    let mut process = 0;
    // SAFETY: any handle value is accepted, and the output is a local.
    unsafe { GetWindowThreadProcessId(HWND(window as *mut _), Some(&mut process)) };
    Some((process, executable(process)?))
}

pub(crate) fn executable(process: u32) -> Option<PathBuf> {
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

/// A full-screen or borderless game covers its whole monitor.
pub(crate) fn fills_monitor(window: HWND) -> bool {
    let mut area = RECT::default();
    let mut monitor = MONITORINFO {
        cbSize: size_of::<MONITORINFO>() as u32,
        ..Default::default()
    };
    // SAFETY: both outputs are valid and `monitor` declares its size; the rest take any handle.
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
        let style = GetWindowLongW(window, GWL_STYLE) as u32;
        covers(area, monitor.rcMonitor, IsZoomed(window).as_bool(), style)
    }
}

/// A maximised window with a title bar is an app, even where it covers the monitor because there is
/// no taskbar or the taskbar hides itself. A maximised borderless window can still be a game.
fn covers(area: RECT, screen: RECT, maximised: bool, style: u32) -> bool {
    !(maximised && style & WS_CAPTION.0 == WS_CAPTION.0)
        && area.left <= screen.left
        && area.top <= screen.top
        && area.right >= screen.right
        && area.bottom >= screen.bottom
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows::Win32::UI::WindowsAndMessaging::WS_POPUP;

    #[test]
    fn a_maximised_window_with_a_title_bar_is_not_full_screen() {
        let screen = RECT {
            left: 0,
            top: 0,
            right: 1920,
            bottom: 1080,
        };
        let taskbar = RECT {
            bottom: 1040,
            ..screen
        };
        let caption = WS_CAPTION.0;
        let popup = WS_POPUP.0;
        assert!(covers(screen, screen, false, popup), "borderless game");
        assert!(
            covers(screen, screen, true, popup),
            "maximised borderless game"
        );
        assert!(
            !covers(screen, screen, true, caption),
            "maximised app, hidden taskbar"
        );
        assert!(
            !covers(taskbar, screen, false, caption),
            "stops at the taskbar"
        );
    }

    #[test]
    fn running_programs_are_sorted_once_each_without_naddle() {
        let names = running_programs();
        let mut sorted = names.clone();
        sorted.sort_by_key(|name| name.to_lowercase());
        sorted.dedup_by(|a, b| a.eq_ignore_ascii_case(b));
        assert_eq!(names, sorted);
        assert!(
            !names
                .iter()
                .any(|name| name.to_lowercase().starts_with("naddle-"))
        );
    }

    #[test]
    fn only_the_panel_stands_in_for_its_game() {
        const GAME: isize = 1;
        const PANEL: isize = 2;
        const OTHER: isize = 3;
        let now = Instant::now();
        let late = now + HANDOVER;
        let open = Panel {
            window: PANEL,
            game: GAME,
            handover: Some(late),
        };
        assert!(open.stands_in(PANEL, GAME, late));
        assert!(!open.stands_in(OTHER, GAME, now));
        assert!(!open.stands_in(PANEL, OTHER, now));
        // Nothing in front: on the way to the panel, and not when the PC is being locked.
        assert!(open.stands_in(0, GAME, now));
        assert!(!open.stands_in(0, GAME, late));
        assert!(!open.stands_in(0, OTHER, now));
        let closed = Panel { window: 0, ..open };
        assert!(!closed.stands_in(PANEL, GAME, now));
        assert!(closed.stands_in(0, GAME, now) && !closed.stands_in(0, GAME, late));
        let never = Panel {
            game: 0,
            handover: None,
            ..closed
        };
        assert!(!never.stands_in(0, GAME, now) && !never.stands_in(OTHER, GAME, now));
    }
}
