//! Capture targets and a Windows Graphics Capture probe that never reads a pixel.

use crate::CapabilityError;
use crate::screen::{ScreenSource, SourceHandle};
use crate::video::{create_device, create_texture};
use std::time::{Duration, Instant};
use windows::Win32::Foundation::{HWND, LPARAM, RECT};
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;
use windows::Win32::Graphics::Gdi::{
    EnumDisplayMonitors, GetMonitorInfoW, HDC, HMONITOR, MONITORINFO, MONITORINFOEXW,
};
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::WindowsAndMessaging::{
    EnumWindows, GWL_EXSTYLE, GetWindowLongW, GetWindowTextLengthW, IsWindowVisible,
    MONITORINFOF_PRIMARY, WS_EX_TOOLWINDOW,
};
use windows::core::BOOL;

#[derive(Clone, Debug)]
pub struct Display {
    pub id: String,
    pub width: u32,
    pub height: u32,
    pub primary: bool,
    handle: isize,
}

impl Display {
    pub fn source(&self) -> SourceHandle {
        SourceHandle::Monitor(self.handle)
    }
}

pub fn displays() -> Result<Vec<Display>, CapabilityError> {
    unsafe extern "system" fn each(monitor: HMONITOR, _: HDC, _: *mut RECT, found: LPARAM) -> BOOL {
        // SAFETY: `found` is the vector passed to EnumDisplayMonitors below, which is still alive
        // and not otherwise borrowed while the enumeration runs.
        let found = unsafe { &mut *(found.0 as *mut Vec<Display>) };
        let mut info = MONITORINFOEXW::default();
        info.monitorInfo.cbSize = size_of::<MONITORINFOEXW>() as u32;
        // SAFETY: `info` declares its extended size, so Windows may fill all of it.
        let read =
            unsafe { GetMonitorInfoW(monitor, (&raw mut info).cast::<MONITORINFO>()).as_bool() };
        if read {
            let name = &info.szDevice;
            let length = name.iter().position(|&c| c == 0).unwrap_or(name.len());
            let area = info.monitorInfo.rcMonitor;
            found.push(Display {
                id: format!("display:{}", String::from_utf16_lossy(&name[..length])),
                width: area.right.abs_diff(area.left),
                height: area.bottom.abs_diff(area.top),
                primary: info.monitorInfo.dwFlags & MONITORINFOF_PRIMARY != 0,
                handle: monitor.0 as isize,
            });
        }
        true.into()
    }

    let mut found = Vec::new();
    // SAFETY: the callback only uses the pointer during this call. Without per-monitor awareness
    // Windows reports scaled sizes; the thread's previous setting is restored straight after.
    let complete = unsafe {
        let previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        let complete =
            EnumDisplayMonitors(None, None, Some(each), LPARAM(&raw mut found as isize)).as_bool();
        SetThreadDpiAwarenessContext(previous);
        complete
    };
    if complete {
        Ok(found)
    } else {
        Err(CapabilityError(
            "Windows could not list the displays".into(),
        ))
    }
}

/// How many windows could be captured. Titles are never read: they can be private.
pub fn eligible_window_count() -> Result<usize, CapabilityError> {
    unsafe extern "system" fn each(window: HWND, count: LPARAM) -> BOOL {
        // SAFETY: `count` points at the counter below; these calls accept any window handle.
        unsafe {
            if IsWindowVisible(window).as_bool()
                && GetWindowTextLengthW(window) > 0
                && GetWindowLongW(window, GWL_EXSTYLE) as u32 & WS_EX_TOOLWINDOW.0 == 0
            {
                *(count.0 as *mut usize) += 1;
            }
        }
        true.into()
    }

    let mut count = 0usize;
    // SAFETY: the callback only uses the pointer during this call.
    unsafe { EnumWindows(Some(each), LPARAM(&raw mut count as isize))? };
    Ok(count)
}

#[derive(Clone, Copy, Debug)]
pub struct FrameProbe {
    pub width: u32,
    pub height: u32,
}

/// Waits for one frame from `display` and reports its size. The pixels are never read.
pub fn probe_frame(display: &Display, timeout: Duration) -> Result<FrameProbe, CapabilityError> {
    let (device, context) = create_device()?;
    let screen = ScreenSource::start(&device, display.source(), true)?;
    let target = create_texture(
        &device,
        screen.width,
        screen.height,
        DXGI_FORMAT_B8G8R8A8_UNORM,
    )?;
    let deadline = Instant::now() + timeout;
    while !screen.copy_latest(&context, &target)? {
        if Instant::now() >= deadline {
            return Err(CapabilityError("no frame arrived in time".into()));
        }
        std::thread::sleep(Duration::from_millis(5));
    }
    Ok(FrameProbe {
        width: screen.width,
        height: screen.height,
    })
}
