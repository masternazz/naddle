//! A running Windows Graphics Capture of one display or window.

use crate::CapabilityError;
use std::cell::Cell;
use std::time::{Duration, Instant};
use windows::Graphics::Capture::{
    Direct3D11CaptureFramePool, GraphicsCaptureItem, GraphicsCaptureSession,
};
use windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
use windows::Graphics::DirectX::DirectXPixelFormat;
use windows::Win32::Foundation::{HWND, RECT};
use windows::Win32::Graphics::Direct3D11::{
    D3D11_BOX, D3D11_TEXTURE2D_DESC, ID3D11Device, ID3D11DeviceContext, ID3D11DeviceContext1,
    ID3D11Texture2D,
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
    /// A generated picture of this size, drawn on the GPU. For `naddle-doctor bench`.
    Synthetic(u32, u32),
}

pub struct ScreenSource {
    /// None for a generated source.
    wgc: Option<Wgc>,
    window: Option<HWND>,
    /// Frame counter and time of the last generated picture.
    generated: Cell<(u32, Option<Instant>)>,
    /// The captured picture's size when it last changed and has not been collected.
    resized: Cell<Option<(u32, u32)>>,
    current: Cell<(u32, u32)>,
    pub width: u32,
    pub height: u32,
}

struct Wgc {
    pool: Direct3D11CaptureFramePool,
    session: GraphicsCaptureSession,
    device: IDirect3DDevice,
}

impl ScreenSource {
    pub fn start(device: &ID3D11Device, handle: SourceHandle) -> Result<Self, CapabilityError> {
        crate::com::initialise()?;
        if let SourceHandle::Synthetic(width, height) = handle {
            return Ok(Self {
                wgc: None,
                window: None,
                generated: Cell::new((0, None)),
                resized: Cell::new(None),
                current: Cell::new((width, height)),
                width,
                height,
            });
        }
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
                SourceHandle::Synthetic(..) => unreachable!("handled above"),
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
            wgc: Some(Wgc {
                pool,
                session,
                device,
            }),
            window,
            generated: Cell::new((0, None)),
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
        let Some(wgc) = &self.wgc else {
            return self.generate(context, target);
        };
        let mut newest = None;
        while let Ok(frame) = wgc.pool.TryGetNextFrame() {
            newest = Some(frame);
        }
        let Some(frame) = newest else {
            return Ok(false);
        };
        let content = frame.ContentSize()?;
        let size = (content.Width.unsigned_abs(), content.Height.unsigned_abs());
        if size != self.current.get() && size.0 > 1 && size.1 > 1 {
            // This frame is still the old size; the next ones will fit the new one.
            wgc.pool.Recreate(
                &wgc.device,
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

impl ScreenSource {
    /// Paints moving coloured bands, at most every 8 ms, with ClearView: cheap on the GPU, so
    /// bench numbers show the pipeline and not the source.
    fn generate(
        &self,
        context: &ID3D11DeviceContext,
        target: &ID3D11Texture2D,
    ) -> Result<bool, CapabilityError> {
        let (count, last) = self.generated.get();
        if last.is_some_and(|at| at.elapsed() < Duration::from_millis(8)) {
            return Ok(false);
        }
        let count = count.wrapping_add(1);
        self.generated.set((count, Some(Instant::now())));
        let context: ID3D11DeviceContext1 = context.cast()?;
        // SAFETY: the target is a render-target texture on the context's device; the rectangles
        // lie inside it.
        unsafe {
            let device = target.GetDevice()?;
            let mut view = None;
            device.CreateRenderTargetView(target, None, Some(&mut view))?;
            let view = view.ok_or_else(|| CapabilityError("no render target".into()))?;
            let (width, height) = (self.width as i32, self.height as i32);
            let bands = 4;
            let band = height / bands;
            for index in 0..bands {
                let phase = (count as f32 * 0.05) + index as f32 * 1.5;
                let colour = [
                    0.5 + 0.5 * phase.sin(),
                    0.5 + 0.5 * (phase * 1.3).sin(),
                    0.5 + 0.5 * (phase * 1.7).cos(),
                    1.0,
                ];
                // The band edges move, so the encoder always has motion to code.
                let shift = (count as i32 * 7) % band.max(1);
                let top = (index * band + shift).min(height - 1);
                let bottom = ((index + 1) * band + shift).min(height).max(top + 1);
                let rect = RECT {
                    left: 0,
                    top,
                    right: width,
                    bottom,
                };
                context.ClearView(&view, &colour, Some(&[rect]));
            }
        }
        Ok(true)
    }
}

impl Drop for ScreenSource {
    fn drop(&mut self) {
        if let Some(wgc) = &self.wgc {
            let _ = wgc.session.Close();
            let _ = wgc.pool.Close();
        }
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
