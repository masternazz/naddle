//! Direct3D plumbing between the capture surface and the encoder.

use crate::CapabilityError;
use std::mem::ManuallyDrop;
use windows::Win32::Foundation::{HMODULE, RECT};
use windows::Win32::Graphics::Direct3D::{
    D3D_DRIVER_TYPE, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_UNKNOWN, D3D_DRIVER_TYPE_WARP,
};
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_NV12, DXGI_RATIONAL, DXGI_SAMPLE_DESC,
};
use windows::Win32::Graphics::Dxgi::IDXGIDevice;
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIAdapter, IDXGIFactory1};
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

/// A device on the graphics card made by `vendor` (a PCI vendor number).
pub(crate) fn create_device_on(
    vendor: u32,
) -> Result<(ID3D11Device, ID3D11DeviceContext), CapabilityError> {
    // SAFETY: a factory and its adapters are only read; enumeration ends with an error.
    let adapter = unsafe {
        let factory: IDXGIFactory1 = CreateDXGIFactory1()?;
        (0..)
            .map_while(|index| factory.EnumAdapters1(index).ok())
            .find(|adapter| adapter.GetDesc1().is_ok_and(|d| d.VendorId == vendor))
    }
    .ok_or_else(|| CapabilityError(format!("no graphics card from vendor {vendor:#06x}")))?;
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

/// A BGRA texture the processor can read back.
pub(crate) fn create_staging(
    device: &ID3D11Device,
    width: u32,
    height: u32,
) -> Result<ID3D11Texture2D, CapabilityError> {
    let description = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_B8G8R8A8_UNORM,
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

/// A black picture the same size as the captured one.
pub(crate) fn create_black(
    device: &ID3D11Device,
    width: u32,
    height: u32,
) -> Result<ID3D11Texture2D, CapabilityError> {
    let black = create_texture(device, width, height, DXGI_FORMAT_B8G8R8A8_UNORM)?;
    // SAFETY: the view is created for a render-target texture on this device.
    unsafe {
        let mut view = None;
        device.CreateRenderTargetView(&black, None, Some(&mut view))?;
        let view = view.ok_or_else(|| CapabilityError("no render target".into()))?;
        let immediate = device.GetImmediateContext()?;
        immediate.ClearRenderTargetView(&view, &[0.0, 0.0, 0.0, 1.0]);
    }
    Ok(black)
}

/// Converts and scales a BGRA picture to the NV12 the encoder takes.
pub struct Converter {
    device: ID3D11Device,
    video: ID3D11VideoDevice,
    context: ID3D11VideoContext,
    enumerator: ID3D11VideoProcessorEnumerator,
    processor: ID3D11VideoProcessor,
    width: u32,
    height: u32,
    /// Where the picture lands: whole, undistorted and centred.
    area: RECT,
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
        Ok(Self {
            device: device.clone(),
            video,
            context,
            enumerator,
            processor,
            width: output.0,
            height: output.1,
            area: fit(input, output),
        })
    }

    /// A new NV12 texture of `picture`.
    // ponytail: a texture per frame, because the encoder holds them for an unknown time. Pool
    // them if allocation shows up in a profile.
    pub fn convert(&self, picture: &ID3D11Texture2D) -> Result<ID3D11Texture2D, CapabilityError> {
        let target = create_texture(&self.device, self.width, self.height, DXGI_FORMAT_NV12)?;
        let input_description = D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC {
            FourCC: 0,
            ViewDimension: D3D11_VPIV_DIMENSION_TEXTURE2D,
            Anonymous: Default::default(),
        };
        let output_description = D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC {
            ViewDimension: D3D11_VPOV_DIMENSION_TEXTURE2D,
            Anonymous: Default::default(),
        };
        // SAFETY: both views are created for live textures on this device. The stream structure
        // owns one reference to the input view, which is released after the blit.
        unsafe {
            let mut input = None;
            self.video.CreateVideoProcessorInputView(
                picture,
                &self.enumerator,
                &input_description,
                Some(&mut input),
            )?;
            let mut output = None;
            self.video.CreateVideoProcessorOutputView(
                &target,
                &self.enumerator,
                &output_description,
                Some(&mut output),
            )?;
            let output = output.ok_or_else(|| CapabilityError("no output view".into()))?;
            self.context.VideoProcessorSetStreamDestRect(
                &self.processor,
                0,
                true,
                Some(&self.area),
            );
            let mut streams = [D3D11_VIDEO_PROCESSOR_STREAM {
                Enable: true.into(),
                pInputSurface: ManuallyDrop::new(input),
                ..Default::default()
            }];
            let result = self
                .context
                .VideoProcessorBlt(&self.processor, &output, 0, &streams);
            ManuallyDrop::drop(&mut streams[0].pInputSurface);
            result?;
        }
        Ok(target)
    }
}

#[cfg(test)]
mod tests {
    use super::fit;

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
