//! Capture targets and a Windows Graphics Capture probe that never reads a pixel.

use crate::CapabilityError;
use std::time::{Duration, Instant};
use windows::Graphics::Capture::{
    Direct3D11CaptureFramePool, GraphicsCaptureItem, GraphicsCaptureSession,
};
use windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
use windows::Graphics::DirectX::DirectXPixelFormat;
use windows::Win32::Foundation::{HMODULE, HWND, LPARAM, RECT};
use windows::Win32::Graphics::Direct3D::D3D_DRIVER_TYPE_HARDWARE;
use windows::Win32::Graphics::Direct3D11::{
    D3D11_CREATE_DEVICE_BGRA_SUPPORT, D3D11_SDK_VERSION, D3D11CreateDevice,
};
use windows::Win32::Graphics::Dxgi::IDXGIDevice;
use windows::Win32::Graphics::Gdi::{
    EnumDisplayMonitors, GetMonitorInfoW, HDC, HMONITOR, MONITORINFO, MONITORINFOEXW,
};
use windows::Win32::System::WinRT::Direct3D11::CreateDirect3D11DeviceFromDXGIDevice;
use windows::Win32::System::WinRT::Graphics::Capture::IGraphicsCaptureItemInterop;
use windows::Win32::System::WinRT::{RO_INIT_MULTITHREADED, RoInitialize};
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::WindowsAndMessaging::{
    EnumWindows, GWL_EXSTYLE, GetWindowLongW, GetWindowTextLengthW, IsWindowVisible,
    MONITORINFOF_PRIMARY, WS_EX_TOOLWINDOW,
};
use windows::core::{BOOL, Interface, factory};

#[derive(Clone, Debug)]
pub struct Display {
    pub id: String,
    pub width: u32,
    pub height: u32,
    pub primary: bool,
    handle: isize,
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

/// Waits for one frame from `display` and reports its size. The frame is dropped unread.
pub fn probe_frame(display: &Display, timeout: Duration) -> Result<FrameProbe, CapabilityError> {
    // SAFETY: initialising the runtime twice on a thread is permitted; a conflicting apartment is
    // reported by the calls that follow.
    unsafe {
        let _ = RoInitialize(RO_INIT_MULTITHREADED);
    }
    if !GraphicsCaptureSession::IsSupported()? {
        return Err(CapabilityError(
            "Windows Graphics Capture is not supported on this system".into(),
        ));
    }
    let mut device = None;
    // SAFETY: the output pointer is valid and the other arguments request a default hardware device.
    unsafe {
        D3D11CreateDevice(
            None,
            D3D_DRIVER_TYPE_HARDWARE,
            HMODULE::default(),
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            None,
            D3D11_SDK_VERSION,
            Some(&mut device),
            None,
            None,
        )?;
    }
    let device = device.ok_or_else(|| CapabilityError("no Direct3D device".into()))?;
    let dxgi: IDXGIDevice = device.cast()?;
    // SAFETY: `dxgi` is a live device.
    let device: IDirect3DDevice = unsafe { CreateDirect3D11DeviceFromDXGIDevice(&dxgi)? }.cast()?;
    let interop = factory::<GraphicsCaptureItem, IGraphicsCaptureItemInterop>()?;
    // SAFETY: the monitor handle came from enumeration; a stale one returns an error.
    let item: GraphicsCaptureItem =
        unsafe { interop.CreateForMonitor(HMONITOR(display.handle as *mut _))? };
    let pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
        &device,
        DirectXPixelFormat::B8G8R8A8UIntNormalized,
        1,
        item.Size()?,
    )?;
    let session = pool.CreateCaptureSession(&item)?;
    // Hides the yellow outline; older Windows lacks the setting.
    let _ = session.SetIsBorderRequired(false);
    session.StartCapture()?;
    let deadline = Instant::now() + timeout;
    let result = loop {
        if let Ok(frame) = pool.TryGetNextFrame() {
            let size = frame.ContentSize();
            let _ = frame.Close();
            break size.map_err(CapabilityError::from);
        }
        if Instant::now() >= deadline {
            break Err(CapabilityError("no frame arrived in time".into()));
        }
        std::thread::sleep(Duration::from_millis(5));
    };
    let _ = session.Close();
    let _ = pool.Close();
    result.map(|size| FrameProbe {
        width: size.Width.unsigned_abs(),
        height: size.Height.unsigned_abs(),
    })
}
