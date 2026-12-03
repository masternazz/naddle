//! Direct3D plumbing between the capture surface and the encoder.

use crate::CapabilityError;
use crate::encoder::ticks;
use std::collections::VecDeque;
use std::mem::ManuallyDrop;
use std::time::Duration;
use windows::Win32::Foundation::{HMODULE, RECT};
use windows::Win32::Graphics::Direct3D::{
    D3D_DRIVER_TYPE, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_UNKNOWN, D3D_DRIVER_TYPE_WARP,
};
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_NV12, DXGI_RATIONAL, DXGI_SAMPLE_DESC,
};
use windows::Win32::Graphics::Dxgi::IDXGIDevice;
use windows::Win32::Graphics::Dxgi::{
    CreateDXGIFactory1, DXGI_ADAPTER_FLAG_SOFTWARE, IDXGIAdapter, IDXGIAdapter1, IDXGIFactory1,
};
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::core::Interface;

/// The name of the graphics card `device` runs on.
pub fn adapter_name(device: &ID3D11Device) -> String {
    // SAFETY: reads the adapter description of a live device.
    unsafe {
        device
            .cast::<IDXGIDevice>()
            .and_then(|dxgi| dxgi.GetAdapter())
            .and_then(|adapter| adapter.GetDesc())
            .map(|desc| {
                let end = desc.Description.iter().position(|&c| c == 0).unwrap_or(128);
                String::from_utf16_lossy(&desc.Description[..end])
            })
            .unwrap_or_else(|_| "unknown adapter".into())
    }
}

/// A hardware device that capture, conversion and encoding can share across threads.
pub fn create_device() -> Result<(ID3D11Device, ID3D11DeviceContext), CapabilityError> {
    // A machine without a graphics driver, such as a plain virtual machine, gets Windows'
    // software rasteriser, which has no video features.
    device_of(
        None,
        D3D_DRIVER_TYPE_HARDWARE,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
    )
    .or_else(|_| device_of(None, D3D_DRIVER_TYPE_WARP, D3D11_CREATE_DEVICE_BGRA_SUPPORT))
}

/// The hardware graphics cards (a PCI vendor number narrows them), the one that drives `monitor`
/// first. Empty on a machine with only a software renderer.
pub(crate) fn gpus(
    monitor: Option<HMONITOR>,
    vendor: Option<u32>,
) -> Result<Vec<IDXGIAdapter1>, CapabilityError> {
    // SAFETY: a factory and its adapters and outputs are only read; enumeration ends with an error.
    let mut found: Vec<IDXGIAdapter1> = unsafe {
        let factory: IDXGIFactory1 = CreateDXGIFactory1()?;
        (0..)
            .map_while(|index| factory.EnumAdapters1(index).ok())
            .filter(|adapter| {
                adapter.GetDesc1().is_ok_and(|d| {
                    d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32 == 0
                        && vendor.is_none_or(|v| d.VendorId == v)
                })
            })
            .collect()
    };
    if let (Some(vendor), true) = (vendor, found.is_empty()) {
        return Err(CapabilityError(format!(
            "no graphics card from vendor {vendor:#06x}"
        )));
    }
    // SAFETY: as above.
    let drives = |adapter: &IDXGIAdapter1| unsafe {
        (0..)
            .map_while(|index| adapter.EnumOutputs(index).ok())
            .any(|output| output.GetDesc().is_ok_and(|d| Some(d.Monitor) == monitor))
    };
    // A stable sort: only the owner moves to the front.
    found.sort_by_key(|adapter| !drives(adapter));
    Ok(found)
}

/// A device on one graphics card, or on the default one.
pub(crate) fn create_device_on(
    adapter: Option<&IDXGIAdapter1>,
) -> Result<(ID3D11Device, ID3D11DeviceContext), CapabilityError> {
    let Some(adapter) = adapter else {
        return create_device();
    };
    device_of(
        Some(&adapter.cast()?),
        D3D_DRIVER_TYPE_UNKNOWN,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
    )
}

fn device_of(
    adapter: Option<&IDXGIAdapter>,
    driver: D3D_DRIVER_TYPE,
    flags: D3D11_CREATE_DEVICE_FLAG,
) -> Result<(ID3D11Device, ID3D11DeviceContext), CapabilityError> {
    let mut device = None;
    let mut context = None;
    // SAFETY: the output pointers are valid; the other arguments request the default adapter.
    unsafe {
        D3D11CreateDevice(
            adapter,
            driver,
            HMODULE::default(),
            flags,
            None,
            D3D11_SDK_VERSION,
            Some(&mut device),
            None,
            Some(&mut context),
        )?;
    }
    let (Some(device), Some(context)) = (device, context) else {
        return Err(CapabilityError("no Direct3D device".into()));
    };
    let protected: ID3D11Multithread = device.cast()?;
    // SAFETY: enabling the device's own lock.
    unsafe {
        let _ = protected.SetMultithreadProtected(true);
    }
    Ok((device, context))
}

pub fn create_texture(
    device: &ID3D11Device,
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
) -> Result<ID3D11Texture2D, CapabilityError> {
    let description = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC {
            Count: 1,
            Quality: 0,
        },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: D3D11_BIND_RENDER_TARGET.0 as u32,
        CPUAccessFlags: 0,
        MiscFlags: 0,
    };
    let mut texture = None;
    // SAFETY: the description is complete and the output pointer valid.
    unsafe { device.CreateTexture2D(&description, None, Some(&mut texture))? };
    texture.ok_or_else(|| CapabilityError("no texture".into()))
}

/// A texture the processor can read back.
pub(crate) fn create_staging(
    device: &ID3D11Device,
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
) -> Result<ID3D11Texture2D, CapabilityError> {
    let description = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC {
            Count: 1,
            Quality: 0,
        },
        Usage: D3D11_USAGE_STAGING,
        BindFlags: 0,
        CPUAccessFlags: D3D11_CPU_ACCESS_READ.0 as u32,
        MiscFlags: 0,
    };
    let mut texture = None;
    // SAFETY: the description is complete and the output pointer valid.
    unsafe { device.CreateTexture2D(&description, None, Some(&mut texture))? };
    texture.ok_or_else(|| CapabilityError("no staging texture".into()))
}

/// The size of the recorded picture: `source` scaled down to `height` (never up), keeping its
/// shape, with even sides. `None` keeps the source height.
pub(crate) fn output_size(source: (u32, u32), height: Option<u32>) -> (u32, u32) {
    let source = (source.0.max(2), source.1.max(2));
    let height = height.unwrap_or(source.1).clamp(2, source.1);
    let width = if height == source.1 {
        source.0
    } else {
        (u64::from(source.0) * u64::from(height) / u64::from(source.1)) as u32
    };
    ((width & !1).max(2), height & !1)
}

fn input_view(
    video: &ID3D11VideoDevice,
    enumerator: &ID3D11VideoProcessorEnumerator,
    picture: &ID3D11Texture2D,
) -> Result<ID3D11VideoProcessorInputView, CapabilityError> {
    let description = D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC {
        FourCC: 0,
        ViewDimension: D3D11_VPIV_DIMENSION_TEXTURE2D,
        Anonymous: Default::default(),
    };
    let mut view = None;
    // SAFETY: the view is created for a live texture on this device.
    unsafe {
        video.CreateVideoProcessorInputView(picture, enumerator, &description, Some(&mut view))?;
    }
    view.ok_or_else(|| CapabilityError("no input view".into()))
}

/// Output pictures kept in rotation. The encoder may hold several; see `Converter::ready`.
const RING: usize = 6;

struct Slot {
    texture: ID3D11Texture2D,
    view: ID3D11VideoProcessorOutputView,
}

/// Converts and scales a BGRA picture to the NV12 the encoder takes, into a fixed ring of
/// textures.
pub struct Converter {
    video: ID3D11VideoDevice,
    context: ID3D11VideoContext,
    enumerator: ID3D11VideoProcessorEnumerator,
    processor: ID3D11VideoProcessor,
    ring: Vec<Slot>,
    /// The slot the next picture goes to.
    next: usize,
    /// Sample times (in Media Foundation ticks) of pictures the encoder may still hold, oldest
    /// first. They leave in order, so the oldest slot is always the next one to come free.
    held: VecDeque<i64>,
    /// A one-pixel black picture, stretched over the output for a masked frame. (A stream with no
    /// input crashes some drivers.)
    black: ID3D11VideoProcessorInputView,
    /// Where the picture lands, and the whole output.
    area: RECT,
    whole: RECT,
    /// Whether the destination rectangle is currently the whole output.
    stretched: bool,
    /// The last input picture and its view, since the same picture is often converted again.
    input: Option<(ID3D11Texture2D, ID3D11VideoProcessorInputView)>,
}

/// The largest centred rectangle of the output with the input's shape.
fn fit(input: (u32, u32), output: (u32, u32)) -> RECT {
    let (iw, ih) = (u64::from(input.0.max(1)), u64::from(input.1.max(1)));
    let (ow, oh) = (u64::from(output.0), u64::from(output.1));
    let (width, height) = if iw * oh >= ih * ow {
        (ow, ow * ih / iw)
    } else {
        (oh * iw / ih, oh)
    };
    // NV12 colour covers pairs of pixels, so the edges stay even.
    let left = (((ow - width) / 2) & !1) as i32;
    let top = (((oh - height) / 2) & !1) as i32;
    RECT {
        left,
        top,
        right: left + width as i32,
        bottom: top + height as i32,
    }
}

impl Converter {
    pub fn new(
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        input: (u32, u32),
        output: (u32, u32),
        frames_per_second: u32,
    ) -> Result<Self, CapabilityError> {
        let video: ID3D11VideoDevice = device.cast()?;
        let context: ID3D11VideoContext = context.cast()?;
        let rate = DXGI_RATIONAL {
            Numerator: frames_per_second,
            Denominator: 1,
        };
        let content = D3D11_VIDEO_PROCESSOR_CONTENT_DESC {
            InputFrameFormat: D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE,
            InputFrameRate: rate,
            InputWidth: input.0,
            InputHeight: input.1,
            OutputFrameRate: rate,
            OutputWidth: output.0,
            OutputHeight: output.1,
            Usage: D3D11_VIDEO_USAGE_PLAYBACK_NORMAL,
        };
        // SAFETY: the description is complete; the processor comes from its own enumerator.
        let (enumerator, processor) = unsafe {
            let enumerator = video.CreateVideoProcessorEnumerator(&content)?;
            let processor = video.CreateVideoProcessor(&enumerator, 0)?;
            // BT.709, studio range: what players assume for HD H.264.
            let colour = D3D11_VIDEO_PROCESSOR_COLOR_SPACE {
                _bitfield: (1 << 2) | (1 << 4),
            };
            context.VideoProcessorSetOutputColorSpace(&processor, &colour);
            let black = D3D11_VIDEO_COLOR {
                Anonymous: D3D11_VIDEO_COLOR_0 {
                    RGBA: D3D11_VIDEO_COLOR_RGBA {
                        R: 0.0,
                        G: 0.0,
                        B: 0.0,
                        A: 1.0,
                    },
                },
            };
            context.VideoProcessorSetOutputBackgroundColor(&processor, false, &black);
            (enumerator, processor)
        };
        let ring = (0..RING)
            .map(|_| {
                let texture = create_texture(device, output.0, output.1, DXGI_FORMAT_NV12)?;
                let description = D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC {
                    ViewDimension: D3D11_VPOV_DIMENSION_TEXTURE2D,
                    Anonymous: Default::default(),
                };
                let mut view = None;
                // SAFETY: the view is created for a live texture on this device.
                unsafe {
                    video.CreateVideoProcessorOutputView(
                        &texture,
                        &enumerator,
                        &description,
                        Some(&mut view),
                    )?;
                }
                let view = view.ok_or_else(|| CapabilityError("no output view".into()))?;
                Ok::<_, CapabilityError>(Slot { texture, view })
            })
            .collect::<Result<Vec<_>, _>>()?;
        let area = fit(input, output);
        let whole = RECT {
            left: 0,
            top: 0,
            right: output.0 as i32,
            bottom: output.1 as i32,
        };
        // SAFETY: the processor is live; the rectangle is copied during the call.
        unsafe {
            context.VideoProcessorSetStreamDestRect(&processor, 0, true, Some(&area));
        }
        let pixel = create_texture(device, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM)?;
        // SAFETY: the view is created for a render-target texture on this device.
        unsafe {
            let mut target = None;
            device.CreateRenderTargetView(&pixel, None, Some(&mut target))?;
            let target = target.ok_or_else(|| CapabilityError("no render target".into()))?;
            device
                .GetImmediateContext()?
                .ClearRenderTargetView(&target, &[0.0, 0.0, 0.0, 1.0]);
        }
        let black = input_view(&video, &enumerator, &pixel)?;
        Ok(Self {
            black,
            area,
            whole,
            stretched: false,
            video,
            context,
            enumerator,
            processor,
            ring,
            next: 0,
            held: VecDeque::new(),
            input: None,
        })
    }

    /// False while the encoder may still hold every texture of the ring: handing one out then
    /// would overwrite a picture it is encoding.
    pub fn ready(&self) -> bool {
        self.held.len() < self.ring.len()
    }

    /// The encoder has produced the frame stamped `time`, so it is done with that picture and
    /// every earlier one.
    pub fn release_through(&mut self, time: Duration) {
        let done = ticks(time);
        while self.held.front().is_some_and(|&held| held <= done) {
            self.held.pop_front();
        }
    }

    /// The next ring texture holding `picture` as NV12, or black for `None`. Only call while
    /// [`Self::ready`]; `time` is the sample time the encoder will be given.
    pub fn convert(
        &mut self,
        picture: Option<&ID3D11Texture2D>,
        time: Duration,
    ) -> Result<ID3D11Texture2D, CapabilityError> {
        debug_assert!(self.ready());
        let input = match picture {
            None => self.black.clone(),
            Some(picture) => {
                if self
                    .input
                    .as_ref()
                    .is_none_or(|(cached, _)| cached.as_raw() != picture.as_raw())
                {
                    let view = input_view(&self.video, &self.enumerator, picture)?;
                    self.input = Some((picture.clone(), view));
                }
                self.input.as_ref().map(|(_, view)| view.clone()).unwrap()
            }
        };
        let stretch = picture.is_none();
        if stretch != self.stretched {
            let area = if stretch { &self.whole } else { &self.area };
            // SAFETY: the processor is live; the rectangle is copied during the call.
            unsafe {
                self.context
                    .VideoProcessorSetStreamDestRect(&self.processor, 0, true, Some(area));
            }
            self.stretched = stretch;
        }
        let slot = &self.ring[self.next];
        // SAFETY: the view and processor are live. The stream structure owns one reference to
        // the input view, which is released after the blit.
        unsafe {
            let mut streams = [D3D11_VIDEO_PROCESSOR_STREAM {
                Enable: true.into(),
                pInputSurface: ManuallyDrop::new(Some(input)),
                ..Default::default()
            }];
            let result = self
                .context
                .VideoProcessorBlt(&self.processor, &slot.view, 0, &streams);
            ManuallyDrop::drop(&mut streams[0].pInputSurface);
            result?;
        }
        self.held.push_back(ticks(time));
        let texture = slot.texture.clone();
        self.next = (self.next + 1) % self.ring.len();
        Ok(texture)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    /// The first luma byte of an NV12 texture.
    fn first_luma(device: &ID3D11Device, texture: &ID3D11Texture2D) -> u8 {
        let mut description = D3D11_TEXTURE2D_DESC::default();
        // SAFETY: plain reads and a copy between textures of the same size and format on one
        // device; the mapped pointer is valid for the first row until Unmap.
        unsafe {
            texture.GetDesc(&mut description);
            description.Usage = D3D11_USAGE_STAGING;
            description.BindFlags = 0;
            description.CPUAccessFlags = D3D11_CPU_ACCESS_READ.0 as u32;
            let mut staging = None;
            device
                .CreateTexture2D(&description, None, Some(&mut staging))
                .unwrap();
            let staging = staging.unwrap();
            let context = device.GetImmediateContext().unwrap();
            context.CopyResource(&staging, texture);
            let mut mapped = D3D11_MAPPED_SUBRESOURCE::default();
            context
                .Map(&staging, 0, D3D11_MAP_READ, 0, Some(&mut mapped))
                .unwrap();
            let luma = *mapped.pData.cast::<u8>();
            context.Unmap(&staging, 0);
            luma
        }
    }

    #[test]
    fn the_ring_waits_for_the_encoder_and_a_masked_frame_is_black() {
        // Needs a Direct3D device with video support; hosted runners without one skip.
        let Ok((device, context)) = create_device() else {
            return;
        };
        let Ok(mut converter) = Converter::new(&device, &context, (320, 240), (320, 240), 60)
        else {
            return;
        };
        let white = create_texture(&device, 320, 240, DXGI_FORMAT_B8G8R8A8_UNORM).unwrap();
        // SAFETY: a render-target view of a texture made on this device.
        unsafe {
            let mut view = None;
            device
                .CreateRenderTargetView(&white, None, Some(&mut view))
                .unwrap();
            context.ClearRenderTargetView(&view.unwrap(), &[1.0; 4]);
        }
        let frame = Duration::from_millis(17);
        for index in 0..RING as u32 {
            assert!(converter.ready());
            let texture = converter.convert(Some(&white), frame * index).unwrap();
            assert!(first_luma(&device, &texture) > 200);
        }
        // Every texture may still be in the encoder: none is handed out.
        assert!(!converter.ready());
        converter.release_through(frame);
        assert!(converter.ready());
        // The slot that comes round again held white; a masked frame must overwrite it.
        let masked = converter.convert(None, frame * 10).unwrap();
        assert!(first_luma(&device, &masked) < 30);
    }

    #[test]
    fn output_size_scales_down_only_and_stays_even() {
        assert_eq!(output_size((3840, 2160), Some(1080)), (1920, 1080));
        assert_eq!(output_size((3440, 1440), Some(720)), (1720, 720));
        assert_eq!(output_size((1280, 720), Some(1080)), (1280, 720));
        assert_eq!(output_size((1921, 1081), None), (1920, 1080));
        assert_eq!(output_size((1366, 768), Some(480)), (852, 480));
    }

    #[test]
    fn a_picture_of_another_shape_is_fitted_not_stretched() {
        let area = |input| {
            let r = fit(input, (1920, 1080));
            (r.left, r.top, r.right, r.bottom)
        };
        assert_eq!(area((3840, 2160)), (0, 0, 1920, 1080));
        assert_eq!(area((1000, 1000)), (420, 0, 1500, 1080));
        assert_eq!(area((2000, 500)), (0, 300, 1920, 780));
    }
}
