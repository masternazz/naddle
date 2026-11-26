//! A running Windows Graphics Capture of one display or window.

use crate::CapabilityError;
use std::cell::Cell;
use windows::Graphics::Capture::{
    Direct3D11CaptureFramePool, GraphicsCaptureItem, GraphicsCaptureSession,
};
use windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
use windows::Graphics::DirectX::DirectXPixelFormat;
use windows::Win32::Foundation::HWND;
use windows::Win32::Graphics::Direct3D11::{
    D3D11_BOX, D3D11_TEXTURE2D_DESC, ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D,
};
use windows::Win32::Graphics::Dxgi::IDXGIDevice;
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::Win32::System::WinRT::Direct3D11::{
    CreateDirect3D11DeviceFromDXGIDevice, IDirect3DDxgiInterfaceAccess,
};
use windows::Win32::System::WinRT::Graphics::Capture::IGraphicsCaptureItemInterop;
use windows::Win32::UI::WindowsAndMessaging::IsWindow;
use windows::core::{Interface, factory};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SourceHandle {
    Monitor(isize),
    Window(isize),
}

pub struct ScreenSource {
    pool: Direct3D11CaptureFramePool,
    session: windows::Graphics::Capture::GraphicsCaptureSession,
    window: Option<HWND>,
    device: IDirect3DDevice,
    /// The captured picture's size when it last changed and has not been collected.
    resized: Cell<Option<(u32, u32)>>,
    current: Cell<(u32, u32)>,
    pub width: u32,
    pub height: u32,
}

impl ScreenSource {
    pub fn start(device: &ID3D11Device, handle: SourceHandle) -> Result<Self, CapabilityError> {
        crate::com::initialise()?;
        if !GraphicsCaptureSession::IsSupported()? {
            return Err(CapabilityError(
                "Windows Graphics Capture is not supported on this system".into(),
            ));
        }
        let dxgi: IDXGIDevice = device.cast()?;
        // SAFETY: `dxgi` is a live device.
        let device: IDirect3DDevice =
            unsafe { CreateDirect3D11DeviceFromDXGIDevice(&dxgi)? }.cast()?;
        let interop = factory::<GraphicsCaptureItem, IGraphicsCaptureItemInterop>()?;
        let mut window = None;
        // SAFETY: a stale handle makes Windows return an error.
        let item: GraphicsCaptureItem = unsafe {
            match handle {
                SourceHandle::Monitor(monitor) => {
                    interop.CreateForMonitor(HMONITOR(monitor as *mut _))?
                }
                SourceHandle::Window(raw) => {
                    let target = HWND(raw as *mut _);
                    // CreateForWindow crashes the process on a destroyed window.
                    if !IsWindow(Some(target)).as_bool() {
                        return Err(CapabilityError("the chosen window is closed".into()));
                    }
                    window = Some(target);
                    interop.CreateForWindow(target)?
                }
            }
        };
        let size = item.Size()?;
        let pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            &device,
            DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2,
            size,
        )?;
        let session = pool.CreateCaptureSession(&item)?;
        // Hides the yellow outline; older Windows lacks the setting.
        let _ = session.SetIsBorderRequired(false);
        session.StartCapture()?;
        Ok(Self {
            pool,
            session,
            window,
            device,
            resized: Cell::new(None),
            current: Cell::new((size.Width.unsigned_abs(), size.Height.unsigned_abs())),
            width: size.Width.unsigned_abs(),
            height: size.Height.unsigned_abs(),
        })
    }

    /// True once the captured window no longer exists. Polled, because the capture item's Closed
    /// event is not delivered to a thread without a message loop.
    pub fn closed(&self) -> bool {
        // SAFETY: IsWindow accepts any value.
        self.window
            .is_some_and(|window| !unsafe { IsWindow(Some(window)) }.as_bool())
    }

    /// The new size, once, after the captured window or display changes size.
    pub fn take_resize(&self) -> Option<(u32, u32)> {
        self.resized.take()
    }

    /// Copies the newest pending frame into `target`. False when nothing changed on screen.
    pub fn copy_latest(
        &self,
        context: &ID3D11DeviceContext,
        target: &ID3D11Texture2D,
    ) -> Result<bool, CapabilityError> {
        let mut newest = None;
        while let Ok(frame) = self.pool.TryGetNextFrame() {
            newest = Some(frame);
        }
        let Some(frame) = newest else {
            return Ok(false);
        };
        let content = frame.ContentSize()?;
        let size = (content.Width.unsigned_abs(), content.Height.unsigned_abs());
        if size != self.current.get() && size.0 > 1 && size.1 > 1 {
            // This frame is still the old size; the next ones will fit the new one.
            self.pool.Recreate(
                &self.device,
                DirectXPixelFormat::B8G8R8A8UIntNormalized,
                2,
                content,
            )?;
            self.current.set(size);
            self.resized.set(Some(size));
            return Ok(false);
        }
        let access: IDirect3DDxgiInterfaceAccess = frame.Surface()?.cast()?;
        // SAFETY: the frame's surface is a texture on our device. The copied region is clipped to
        // both textures, so a resized window cannot read or write out of bounds.
        unsafe {
            let source: ID3D11Texture2D = access.GetInterface()?;
            let mut from = D3D11_TEXTURE2D_DESC::default();
            source.GetDesc(&mut from);
            let mut to = D3D11_TEXTURE2D_DESC::default();
            target.GetDesc(&mut to);
            let region = D3D11_BOX {
                left: 0,
                top: 0,
                front: 0,
                right: from.Width.min(to.Width),
                bottom: from.Height.min(to.Height),
                back: 1,
            };
            context.CopySubresourceRegion(target, 0, 0, 0, 0, &source, 0, Some(&region));
        }
        let _ = frame.Close();
        Ok(true)
    }
}

impl Drop for ScreenSource {
    fn drop(&mut self) {
        let _ = self.session.Close();
        let _ = self.pool.Close();
    }
}

#[cfg(test)]
mod tests {
    use super::{ScreenSource, SourceHandle};
    use crate::capture;
    use crate::video::create_device;

    #[test]
    fn capture_can_start_again_after_its_thread_has_exited() {
        let Ok(displays) = capture::displays() else {
            return;
        };
        let Some(source) = displays.first().map(capture::Display::source) else {
            return;
        };
        for _ in 0..3 {
            std::thread::spawn(move || {
                if let Ok((device, _)) = create_device() {
                    ScreenSource::start(&device, source).unwrap();
                }
            })
            .join()
            .unwrap();
        }
    }

    #[test]
    fn a_destroyed_window_is_an_error_not_a_crash() {
        // Needs a Direct3D device; hosted runners without one skip.
        let Ok((device, _)) = create_device() else {
            return;
        };
        assert!(ScreenSource::start(&device, SourceHandle::Window(0x7FFF_FFF0)).is_err());
    }
}
