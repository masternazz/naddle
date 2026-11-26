//! Direct3D plumbing between the capture surface and the encoder.

use crate::CapabilityError;
use std::mem::ManuallyDrop;
use windows::Win32::Foundation::{HMODULE, RECT};
use windows::Win32::Graphics::Direct3D::D3D_DRIVER_TYPE_HARDWARE;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_NV12, DXGI_RATIONAL, DXGI_SAMPLE_DESC,
};
use windows::core::Interface;

/// A hardware device that capture, conversion and encoding can share across threads.
pub fn create_device() -> Result<(ID3D11Device, ID3D11DeviceContext), CapabilityError> {
    let mut device = None;
    let mut context = None;
    // SAFETY: the output pointers are valid; the other arguments request the default adapter.
    unsafe {
        D3D11CreateDevice(
            None,
            D3D_DRIVER_TYPE_HARDWARE,
            HMODULE::default(),
            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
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

/// Converts and scales a BGRA picture to the NV12 the encoder takes.
pub struct Converter {
    device: ID3D11Device,
    video: ID3D11VideoDevice,
    context: ID3D11VideoContext,
    enumerator: ID3D11VideoProcessorEnumerator,
    processor: ID3D11VideoProcessor,
    /// The picture to convert. Capture copies into it.
    pub source: ID3D11Texture2D,
    width: u32,
    height: u32,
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
            (enumerator, processor)
        };
        Ok(Self {
            source: create_texture(device, input.0, input.1, DXGI_FORMAT_B8G8R8A8_UNORM)?,
            device: device.clone(),
            video,
            context,
            enumerator,
            processor,
            width: output.0,
            height: output.1,
        })
    }

    /// A new NV12 texture of the current source picture.
    // ponytail: a texture per frame, because the encoder holds them for an unknown time. Pool
    // them if allocation shows up in a profile.
    pub fn convert(&self) -> Result<ID3D11Texture2D, CapabilityError> {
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
                &self.source,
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
            let area = RECT {
                left: 0,
                top: 0,
                right: self.width as i32,
                bottom: self.height as i32,
            };
            self.context
                .VideoProcessorSetStreamDestRect(&self.processor, 0, true, Some(&area));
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
