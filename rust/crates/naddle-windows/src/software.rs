//! H.264 on the processor, through the synchronous Media Foundation encoder.

use crate::CapabilityError;
use crate::encoder::{
    EncodedFrame, VideoFormat, encoded_frame, sequence_header, ticks, tune, video_type,
};
use crate::nv12;
use crate::video::{Converter, create_staging};
use std::mem::ManuallyDrop;
use std::time::Duration;
use windows::Win32::Graphics::Direct3D11::{
    D3D11_MAP_READ, D3D11_MAPPED_SUBRESOURCE, ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_NV12};
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Variant::VARIANT;
use windows::core::Interface;

/// An NV12 picture of studio-range black.
fn black(width: usize, height: usize) -> Vec<u8> {
    let mut picture = vec![16; width * height];
    picture.resize(width * height * 3 / 2, 128);
    picture
}

/// How a captured picture becomes NV12 on the way to the encoder.
enum Input {
    /// The card's video processor scales and converts; only the small NV12 result is read back.
    Gpu {
        converter: Converter,
        staging: ID3D11Texture2D,
    },
    /// No video processor (a plain virtual machine): the whole BGRA picture is read back and the
    /// processor scales it while converting.
    Scalar { staging: ID3D11Texture2D },
}

impl Input {
    fn open(
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        source: (u32, u32),
        format: &VideoFormat,
    ) -> Result<Self, CapabilityError> {
        let size = (format.width, format.height);
        let gpu = Converter::new(device, context, source, size, format.frames_per_second).and_then(
            |converter| {
                let staging = create_staging(device, size.0, size.1, DXGI_FORMAT_NV12)?;
                Ok(Self::Gpu { converter, staging })
            },
        );
        match gpu {
            Ok(input) => Ok(input),
            Err(_) => Ok(Self::Scalar {
                staging: create_staging(device, source.0, source.1, DXGI_FORMAT_B8G8R8A8_UNORM)?,
            }),
        }
    }
}

pub(crate) struct SoftwareEncoder {
    transform: IMFTransform,
    context: ID3D11DeviceContext,
    input: Input,
    /// The captured picture's size.
    source: (u32, u32),
    format: VideoFormat,
    output: Vec<EncodedFrame>,
    pub name: String,
}

impl SoftwareEncoder {
    /// Media Foundation must be started. `source` is the size of the captured picture.
    pub fn new(
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        source: (u32, u32),
        format: VideoFormat,
    ) -> Result<Self, CapabilityError> {
        let activate = crate::media_foundation::software_h264()?
            .into_iter()
            .next()
            .ok_or_else(|| CapabilityError("Windows has no software H.264 encoder".into()))?;
        let name = crate::media_foundation::friendly_name(&activate);
        // SAFETY: standard synchronous transform set-up.
        let transform: IMFTransform = unsafe {
            let transform: IMFTransform = activate.ActivateObject()?;
            tune(&transform, &format);
            // The game needs the processor more than the clip needs the last bit of quality.
            if let Ok(codec) = transform.cast::<ICodecAPI>() {
                let fastest = VARIANT::from(0u32);
                let _ = codec.SetValue(&CODECAPI_AVEncCommonQualityVsSpeed, &fastest);
            }
            transform.SetOutputType(0, &video_type(&MFVideoFormat_H264, &format)?, 0)?;
            transform.SetInputType(0, &video_type(&MFVideoFormat_NV12, &format)?, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)?;
            transform
        };
        Ok(Self {
            transform,
            context: context.clone(),
            input: Input::open(device, context, source, &format)?,
            source,
            format,
            output: Vec::new(),
            name,
        })
    }

    /// `None` encodes a black picture.
    pub fn submit(
        &mut self,
        picture: Option<&ID3D11Texture2D>,
        time: Duration,
        duration: Duration,
    ) -> Result<(), CapabilityError> {
        let (width, height) = (self.format.width as usize, self.format.height as usize);
        let nv12 = match (&mut self.input, picture) {
            (_, None) => black(width, height),
            (Input::Gpu { converter, staging }, picture) => {
                let converted = converter.convert(picture, time)?;
                // SAFETY: the staging texture matches the converted one; the mapped pointer
                // covers both planes (luma rows, then chroma rows, `RowPitch` apart) until Unmap.
                let nv12 = unsafe {
                    self.context.CopyResource(&*staging, &converted);
                    let mut mapped = D3D11_MAPPED_SUBRESOURCE::default();
                    self.context
                        .Map(&*staging, 0, D3D11_MAP_READ, 0, Some(&mut mapped))?;
                    let stride = mapped.RowPitch as usize;
                    let planes = std::slice::from_raw_parts(
                        mapped.pData.cast::<u8>(),
                        stride * height * 3 / 2,
                    );
                    let mut nv12 = Vec::with_capacity(width * height * 3 / 2);
                    for row in 0..height * 3 / 2 {
                        nv12.extend_from_slice(&planes[row * stride..][..width]);
                    }
                    self.context.Unmap(&*staging, 0);
                    nv12
                };
                // The copy is complete, so the picture is free at once.
                converter.release_through(time);
                nv12
            }
            (Input::Scalar { staging }, Some(picture)) => {
                // SAFETY: the staging texture matches the picture's size and format. The mapped
                // pointer covers `RowPitch` bytes for each of its rows until Unmap.
                unsafe {
                    self.context.CopyResource(&*staging, picture);
                    let mut mapped = D3D11_MAPPED_SUBRESOURCE::default();
                    self.context
                        .Map(&*staging, 0, D3D11_MAP_READ, 0, Some(&mut mapped))?;
                    let stride = mapped.RowPitch as usize;
                    let source = (self.source.0 as usize, self.source.1 as usize);
                    let bgra =
                        std::slice::from_raw_parts(mapped.pData.cast::<u8>(), stride * source.1);
                    let nv12 = nv12::from_bgra(bgra, stride, source, (width, height));
                    self.context.Unmap(&*staging, 0);
                    nv12
                }
            }
        };
        // SAFETY: the buffer is created for exactly these bytes and written while locked.
        unsafe {
            let buffer = MFCreateMemoryBuffer(nv12.len() as u32)?;
            let mut start = std::ptr::null_mut();
            buffer.Lock(&mut start, None, None)?;
            std::ptr::copy_nonoverlapping(nv12.as_ptr(), start, nv12.len());
            buffer.Unlock()?;
            buffer.SetCurrentLength(nv12.len() as u32)?;
            let sample = MFCreateSample()?;
            sample.AddBuffer(&buffer)?;
            sample.SetSampleTime(ticks(time))?;
            sample.SetSampleDuration(ticks(duration))?;
            self.transform.ProcessInput(0, &sample, 0)?;
        }
        // A synchronous encoder must be emptied before it takes the next picture.
        while self.collect()? {}
        Ok(())
    }

    /// Takes one finished frame, if any.
    fn collect(&mut self) -> Result<bool, CapabilityError> {
        // SAFETY: the output sample is allocated at the size the encoder asks for, and both
        // references in the structure are released exactly once.
        let (result, sample) = unsafe {
            let size = self.transform.GetOutputStreamInfo(0)?.cbSize;
            let sample = MFCreateSample()?;
            sample.AddBuffer(&MFCreateMemoryBuffer(size)?)?;
            let mut buffers = [MFT_OUTPUT_DATA_BUFFER {
                pSample: ManuallyDrop::new(Some(sample)),
                ..Default::default()
            }];
            let mut status = 0;
            let result = self.transform.ProcessOutput(0, &mut buffers, &mut status);
            let sample = ManuallyDrop::take(&mut buffers[0].pSample);
            drop(ManuallyDrop::take(&mut buffers[0].pEvents));
            (result, sample)
        };
        match result {
            Err(error) if error.code() == MF_E_TRANSFORM_NEED_MORE_INPUT => return Ok(false),
            Err(error) if error.code() == MF_E_TRANSFORM_STREAM_CHANGE => {
                // SAFETY: accepting the type the encoder now proposes.
                unsafe {
                    let proposed = self.transform.GetOutputAvailableType(0, 0)?;
                    self.transform.SetOutputType(0, &proposed, 0)?;
                }
                return Ok(true);
            }
            other => other?,
        }
        let sample = sample.ok_or_else(|| CapabilityError("the encoder gave no sample".into()))?;
        self.output.push(encoded_frame(&sample)?);
        Ok(true)
    }

    /// A source of a new size is scaled into the same output. Without a video processor the
    /// picture size cannot follow, so the caller keeps the old one.
    pub fn rescale(
        &mut self,
        device: &ID3D11Device,
        source: (u32, u32),
    ) -> Result<bool, CapabilityError> {
        let Input::Gpu { converter, .. } = &mut self.input else {
            return Ok(false);
        };
        *converter = Converter::new(
            device,
            &self.context,
            source,
            (self.format.width, self.format.height),
            self.format.frames_per_second,
        )?;
        self.source = source;
        Ok(true)
    }

    pub fn poll(&mut self, output: &mut Vec<EncodedFrame>) {
        output.append(&mut self.output);
    }

    /// Takes the frames the encoder still holds. It takes no more pictures afterwards.
    pub fn finish(&mut self) -> Result<(), CapabilityError> {
        // SAFETY: a plain message to the transform that owns this state.
        unsafe {
            self.transform
                .ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)?
        };
        while self.collect()? {}
        Ok(())
    }

    pub fn format(&self) -> Result<VideoFormat, CapabilityError> {
        sequence_header(&self.transform, &self.format)
    }
}
