//! Capture targets and a Windows Graphics Capture probe that never reads a pixel.

use crate::CapabilityError;
use crate::screen::{ScreenSource, SourceHandle};
use crate::video::{create_device, create_texture};
use std::collections::HashMap;
use std::time::{Duration, Instant};
use windows::Win32::Devices::Display::{
    DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,
    DISPLAYCONFIG_DEVICE_INFO_HEADER, DISPLAYCONFIG_MODE_INFO, DISPLAYCONFIG_PATH_INFO,
    DISPLAYCONFIG_SOURCE_DEVICE_NAME, DISPLAYCONFIG_TARGET_DEVICE_NAME, DisplayConfigGetDeviceInfo,
    GetDisplayConfigBufferSizes, QDC_ONLY_ACTIVE_PATHS, QueryDisplayConfig,
};
use windows::Win32::Foundation::{ERROR_SUCCESS, HWND, LPARAM, RECT};
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;
use windows::Win32::Graphics::Gdi::{
    DISPLAY_DEVICEW, EnumDisplayDevicesW, EnumDisplayMonitors, GetMonitorInfoW, HDC, HMONITOR,
    MONITORINFO, MONITORINFOEXW,
};
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::WindowsAndMessaging::{
    EnumWindows, GWL_EXSTYLE, GetWindowLongW, GetWindowTextLengthW, IsWindowVisible,
    MONITORINFOF_PRIMARY, WS_EX_TOOLWINDOW,
};
use windows::core::{BOOL, HSTRING};

#[derive(Clone, Debug)]
pub struct Display {
    pub id: String,
    /// Monitor model name reported by Windows, or empty when unavailable.
    pub name: String,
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

fn utf16_string(buffer: &[u16]) -> String {
    let length = buffer.iter().position(|&c| c == 0).unwrap_or(buffer.len());
    String::from_utf16_lossy(&buffer[..length])
}

/// Drops whitespace and generic Windows placeholder names that say nothing about the monitor.
fn clean_monitor_name(raw: &str) -> String {
    let trimmed = raw.trim();
    if trimmed.eq_ignore_ascii_case("Generic PnP Monitor")
        || trimmed.eq_ignore_ascii_case("Generic Non-PnP Monitor")
    {
        String::new()
    } else {
        trimmed.to_string()
    }
}

/// Maps GDI device names (such as `\\.\DISPLAY1`) to friendly monitor names from DisplayConfig.
fn monitor_names() -> HashMap<String, String> {
    let mut names: HashMap<String, String> = HashMap::new();
    // SAFETY: buffers are sized by GetDisplayConfigBufferSizes and each request header matches its struct.
    unsafe {
        let (mut paths, mut modes) = (0, 0);
        if GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &mut paths, &mut modes).is_err() {
            return names;
        }
        let mut path_list = vec![DISPLAYCONFIG_PATH_INFO::default(); paths as usize];
        let mut mode_list = vec![DISPLAYCONFIG_MODE_INFO::default(); modes as usize];
        if QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS,
            &mut paths,
            path_list.as_mut_ptr(),
            &mut modes,
            mode_list.as_mut_ptr(),
            None,
        )
        .is_err()
        {
            return names;
        }
        for path in &path_list[..paths as usize] {
            let mut source = DISPLAYCONFIG_SOURCE_DEVICE_NAME {
                header: DISPLAYCONFIG_DEVICE_INFO_HEADER {
                    r#type: DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                    size: size_of::<DISPLAYCONFIG_SOURCE_DEVICE_NAME>() as u32,
                    adapterId: path.sourceInfo.adapterId,
                    id: path.sourceInfo.id,
                },
                ..Default::default()
            };
            if DisplayConfigGetDeviceInfo(&mut source.header) != ERROR_SUCCESS.0 as i32 {
                continue;
            }
            let gdi = utf16_string(&source.viewGdiDeviceName);
            if gdi.is_empty() {
                continue;
            }

            let mut target = DISPLAYCONFIG_TARGET_DEVICE_NAME {
                header: DISPLAYCONFIG_DEVICE_INFO_HEADER {
                    r#type: DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,
                    size: size_of::<DISPLAYCONFIG_TARGET_DEVICE_NAME>() as u32,
                    adapterId: path.targetInfo.adapterId,
                    id: path.targetInfo.id,
                },
                ..Default::default()
            };
            if DisplayConfigGetDeviceInfo(&mut target.header) != ERROR_SUCCESS.0 as i32 {
                continue;
            }
            let friendly = clean_monitor_name(&utf16_string(&target.monitorFriendlyDeviceName));
            if friendly.is_empty() {
                continue;
            }

            names
                .entry(gdi)
                .and_modify(|existing| {
                    if !existing.split(" / ").any(|part| part == friendly) {
                        existing.push_str(" / ");
                        existing.push_str(&friendly);
                    }
                })
                .or_insert(friendly);
        }
    }
    names
}

fn fallback_monitor_name(gdi_device: &str) -> String {
    let mut device = DISPLAY_DEVICEW {
        cb: size_of::<DISPLAY_DEVICEW>() as u32,
        ..Default::default()
    };
    let wide = HSTRING::from(gdi_device);
    // SAFETY: `device` declares its size and `wide` outlives the call.
    if unsafe { EnumDisplayDevicesW(&wide, 0, &mut device, 0).as_bool() } {
        clean_monitor_name(&utf16_string(&device.DeviceString))
    } else {
        String::new()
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
            let gdi_device = utf16_string(&info.szDevice);
            let area = info.monitorInfo.rcMonitor;
            found.push(Display {
                id: format!("display:{gdi_device}"),
                name: String::new(),
                width: area.right.abs_diff(area.left),
                height: area.bottom.abs_diff(area.top),
                primary: info.monitorInfo.dwFlags & MONITORINFOF_PRIMARY != 0,
                handle: monitor.0 as isize,
            });
        }
        true.into()
    }

    let mut found: Vec<Display> = Vec::new();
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
        let names = monitor_names();
        for display in &mut found {
            let gdi_device = display.id.strip_prefix("display:").unwrap_or(&display.id);
            display.name = names
                .get(gdi_device)
                .cloned()
                .unwrap_or_else(|| fallback_monitor_name(gdi_device));
        }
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

#[cfg(test)]
mod tests {
    use super::clean_monitor_name;

    #[test]
    fn clean_monitor_name_keeps_real_names_and_drops_placeholders() {
        assert_eq!(clean_monitor_name("  LG ULTRAGEAR  "), "LG ULTRAGEAR");
        assert_eq!(clean_monitor_name("Dell U2723QE"), "Dell U2723QE");
        assert_eq!(clean_monitor_name("Generic PnP Monitor"), "");
        assert_eq!(clean_monitor_name("generic non-pnp monitor"), "");
        assert_eq!(clean_monitor_name("   "), "");
    }
}
