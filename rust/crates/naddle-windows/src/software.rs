//! H.264 on the processor, through the synchronous Media Foundation encoder.

use crate::CapabilityError;
use crate::encoder::{
    EncodedFrame, VideoFormat, encoded_frame, sequence_header, ticks, tune, video_type,
};
use crate::nv12;
use crate::video::create_staging;
use std::mem::ManuallyDrop;
use std::time::Duration;
use windows::Win32::Graphics::Direct3D11::{
    D3D11_MAP_READ, D3D11_MAPPED_SUBRESOURCE, ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D,
};
use windows::Win32::Media::MediaFoundation::*;

/// An NV12 picture of studio-range black.
fn black(width: usize, height: usize) -> Vec<u8> {
    let mut picture = vec![16; width * height];
    picture.resize(width * height * 3 / 2, 128);
    picture
}

pub(crate) struct SoftwareEncoder {
    transform: IMFTransform,
    context: ID3D11DeviceContext,
    /// A copy of the picture that the processor can read.
    staging: ID3D11Texture2D,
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
            transform.SetOutputType(0, &video_type(&MFVideoFormat_H264, &format)?, 0)?;
            transform.SetInputType(0, &video_type(&MFVideoFormat_NV12, &format)?, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)?;
            transform
        };
        Ok(Self {
            transform,
            context: context.clone(),
            staging: create_staging(device, source.0, source.1)?,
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
        // SAFETY: the staging texture matches the picture's size and format. The mapped pointer
        // covers `RowPitch` bytes for each of its rows until Unmap.
        let nv12 = match picture {
            None => black(width, height),
            // SAFETY: as above.
            Some(picture) => unsafe {
                self.context.CopyResource(&self.staging, picture);
                let mut mapped = D3D11_MAPPED_SUBRESOURCE::default();
                self.context
                    .Map(&self.staging, 0, D3D11_MAP_READ, 0, Some(&mut mapped))?;
                let stride = mapped.RowPitch as usize;
                let bgra = std::slice::from_raw_parts(mapped.pData.cast::<u8>(), stride * height);
                let nv12 = nv12::from_bgra(bgra, stride, width, height);
                self.context.Unmap(&self.staging, 0);
                nv12
            },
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

    pub fn poll(&mut self, output: &mut Vec<EncodedFrame>) {
        output.append(&mut self.output);
    }

    pub fn format(&self) -> Result<VideoFormat, CapabilityError> {
        sequence_header(&self.transform, &self.format)
    }
}
