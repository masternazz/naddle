//! A running Windows Graphics Capture of one display or window.

use crate::CapabilityError;
use crate::hdr::HdrWatch;
use crate::tonemap::{ToneMap, hdr_texture};
use std::cell::{Cell, RefCell};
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
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_R16G16B16A16_FLOAT;
use windows::Win32::Graphics::Dxgi::IDXGIDevice;
use windows::Win32::Graphics::Gdi::{HMONITOR, MONITOR_DEFAULTTONEAREST, MonitorFromWindow};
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
    /// The same, drawn as half-float HDR and tone mapped through the real pass.
    SyntheticHdr(u32, u32),
}

/// How often the captured monitor is asked whether it is in HDR.
const HDR_CHECK: Duration = Duration::from_secs(1);

/// The HDR to SDR state of a capture. The pass is built the first time a monitor is in HDR and
/// kept. If it cannot be built, capture stays on the plain BGRA path.
struct Hdr {
    watch: HdrWatch,
    pass: Option<ToneMap>,
    on: bool,
    broken: bool,
    /// None asks for a check at the next frame.
    checked: Option<Instant>,
}

impl Hdr {
    /// Asks the monitor about HDR and returns the format the frame pool should have. Builds
    /// the pass the first time it is needed; if that fails, HDR is given up for good.
    fn settle(&mut self, device: &ID3D11Device, handle: SourceHandle) -> DirectXPixelFormat {
        let monitor = match handle {
            SourceHandle::Monitor(monitor) => Some(HMONITOR(monitor as *mut _)),
            // SAFETY: a stale handle gives the nearest monitor rather than a fault.
            SourceHandle::Window(window) => {
                Some(unsafe { MonitorFromWindow(HWND(window as *mut _), MONITOR_DEFAULTTONEAREST) })
            }
            _ => None,
        };
        let white = monitor
            .filter(|_| !self.broken)
            .and_then(|monitor| self.watch.sdr_white_nits(monitor));
        self.on = false;
        if let Some(nits) = white {
            if self.pass.is_none() {
                match ToneMap::new(device) {
                    Ok(pass) => self.pass = Some(pass),
                    Err(_) => self.broken = true,
                }
            }
            if let Some(pass) = &mut self.pass {
                pass.set_white(nits);
                self.on = true;
            }
        }
        if self.on {
            DirectXPixelFormat::R16G16B16A16Float
        } else {
            DirectXPixelFormat::B8G8R8A8UIntNormalized
        }
    }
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
    handle: SourceHandle,
    device: ID3D11Device,
    hdr: RefCell<Hdr>,
    /// The half-float canvas of a generated HDR source.
    canvas: Option<ID3D11Texture2D>,
    pub width: u32,
    pub height: u32,
}

struct Wgc {
    pool: Direct3D11CaptureFramePool,
    session: GraphicsCaptureSession,
    device: IDirect3DDevice,
}

impl ScreenSource {
    pub fn start(
        device: &ID3D11Device,
        handle: SourceHandle,
        show_cursor: bool,
    ) -> Result<Self, CapabilityError> {
        crate::com::initialise()?;
        let hdr = RefCell::new(Hdr {
            watch: HdrWatch::default(),
            pass: None,
            on: false,
            broken: false,
            checked: None,
        });
        if let SourceHandle::Synthetic(width, height) | SourceHandle::SyntheticHdr(width, height) =
            handle
        {
            let hdr_source = matches!(handle, SourceHandle::SyntheticHdr(..));
            let mut canvas = None;
            if hdr_source {
                let mut pass = ToneMap::new(device)?;
                pass.set_white(200.0);
                hdr.borrow_mut().pass = Some(pass);
                canvas = Some(hdr_texture(device, width, height)?);
            }
            return Ok(Self {
                wgc: None,
                window: None,
                generated: Cell::new((0, None)),
                resized: Cell::new(None),
                current: Cell::new((width, height)),
                handle,
                device: device.clone(),
                hdr,
                canvas,
                width,
                height,
            });
        }
        let d3d = device;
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
                SourceHandle::Synthetic(..) | SourceHandle::SyntheticHdr(..) => {
                    unreachable!("handled above")
                }
            }
        };
        let size = item.Size()?;
        let mut state = Hdr {
            watch: HdrWatch::default(),
            pass: None,
            on: false,
            broken: false,
            checked: Some(Instant::now()),
        };
        let format = state.settle(d3d, handle);
        let pool = Direct3D11CaptureFramePool::CreateFreeThreaded(&device, format, 2, size)?;
        let session = pool.CreateCaptureSession(&item)?;
        // Hides the yellow outline; older Windows lacks the setting.
        let _ = session.SetIsBorderRequired(false);
        let _ = session.SetIsCursorCaptureEnabled(show_cursor);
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
            handle,
            device: d3d.clone(),
            hdr: RefCell::new(state),
            canvas: None,
            width: size.Width.unsigned_abs(),
            height: size.Height.unsigned_abs(),
        })
    }

    /// Shows or hides the pointer, from the next frame. Windows before 2004 cannot, and keep it.
    pub fn set_cursor(&self, show: bool) {
        if let Some(wgc) = &self.wgc {
            let _ = wgc.session.SetIsCursorCaptureEnabled(show);
        }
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
        self.watch(wgc);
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
            let hdr = self.hdr.borrow_mut();
            let format = if hdr.on {
                DirectXPixelFormat::R16G16B16A16Float
            } else {
                DirectXPixelFormat::B8G8R8A8UIntNormalized
            };
            wgc.pool.Recreate(&wgc.device, format, 2, content)?;
            // A new size often means another monitor: ask again at once.
            drop(hdr);
            self.hdr.borrow_mut().checked = None;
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
            if from.Format == DXGI_FORMAT_R16G16B16A16_FLOAT {
                // Tone mapped into `target`. A frame in this format cannot arrive without a pass.
                let mut hdr = self.hdr.borrow_mut();
                let drawn = hdr.pass.as_mut().map(|pass| pass.draw(&source, target));
                if !matches!(drawn, Some(Ok(()))) {
                    // Back to plain capture at the next frame rather than ending the recording.
                    hdr.broken = true;
                    hdr.checked = None;
                    let _ = frame.Close();
                    return Ok(false);
                }
            } else {
                context.CopySubresourceRegion(target, 0, 0, 0, 0, &source, 0, Some(&region));
            }
        }
        let _ = frame.Close();
        Ok(true)
    }
}

impl ScreenSource {
    /// About once a second, asks whether the monitor's HDR has been switched, and if so gives the
    /// frame pool the other format. A failed switch is tried again a second later.
    fn watch(&self, wgc: &Wgc) {
        let mut hdr = self.hdr.borrow_mut();
        if hdr.checked.is_some_and(|at| at.elapsed() < HDR_CHECK) {
            return;
        }
        hdr.checked = Some(Instant::now());
        let was = hdr.on;
        let format = hdr.settle(&self.device, self.handle);
        if hdr.on != was {
            let (width, height) = self.current.get();
            let size = windows::Graphics::SizeInt32 {
                Width: width as i32,
                Height: height as i32,
            };
            if wgc.pool.Recreate(&wgc.device, format, 2, size).is_err() {
                hdr.on = was;
            }
        }
    }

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
        // A generated HDR picture is drawn on the half-float canvas, four times as bright as the
        // SDR one, and tone mapped into the target.
        let (canvas, gain) = match &self.canvas {
            Some(canvas) => (canvas, 4.0),
            None => (target, 1.0),
        };
        // SAFETY: the canvas is a render-target texture on the context's device; the rectangles
        // lie inside it.
        unsafe {
            let device = canvas.GetDevice()?;
            let mut view = None;
            device.CreateRenderTargetView(canvas, None, Some(&mut view))?;
            let view = view.ok_or_else(|| CapabilityError("no render target".into()))?;
            let (width, height) = (self.width as i32, self.height as i32);
            let bands = 4;
            let band = height / bands;
            for index in 0..bands {
                let phase = (count as f32 * 0.05) + index as f32 * 1.5;
                let colour = [
                    gain * (0.5 + 0.5 * phase.sin()),
                    gain * (0.5 + 0.5 * (phase * 1.3).sin()),
                    gain * (0.5 + 0.5 * (phase * 1.7).cos()),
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
        if self.canvas.is_some() {
            let mut hdr = self.hdr.borrow_mut();
            if let Some(pass) = hdr.pass.as_mut() {
                pass.draw(canvas, target)?;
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
                    ScreenSource::start(&device, source, true).unwrap();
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
        assert!(ScreenSource::start(&device, SourceHandle::Window(0x7FFF_FFF0), true).is_err());
    }
}
