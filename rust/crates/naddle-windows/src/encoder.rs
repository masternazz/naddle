//! A hardware H.264 or HEVC encoder driven through its asynchronous Media Foundation interface.

use crate::CapabilityError;
use naddle_core::{RateControl, VideoCodec};
use std::mem::ManuallyDrop;
use std::time::Duration;
use windows::Win32::Graphics::Direct3D11::{ID3D11Device, ID3D11Texture2D};
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::CoTaskMemFree;
use windows::Win32::System::Variant::VARIANT;
use windows::core::{GUID, Interface};

/// Encoder choices from the Advanced settings.
#[derive(Clone, Copy, Debug)]
pub struct Tuning {
    pub rate_control: RateControl,
    pub keyframe_seconds: u32,
}

impl Default for Tuning {
    fn default() -> Self {
        Self {
            rate_control: RateControl::Variable,
            keyframe_seconds: 2,
        }
    }
}

#[derive(Clone, Debug)]
pub struct VideoFormat {
    pub width: u32,
    pub height: u32,
    pub frames_per_second: u32,
    pub bits_per_second: u32,
    pub codec: VideoCodec,
    pub tuning: Tuning,
    /// SPS and PPS (and VPS for HEVC), which the clip file needs up front.
    pub sequence_header: Vec<u8>,
}

#[derive(Debug)]
pub struct EncodedFrame {
    pub time: Duration,
    pub keyframe: bool,
    pub data: Vec<u8>,
}

/// The Media Foundation name of the compressed format.
pub(crate) fn subtype(codec: VideoCodec) -> GUID {
    match codec {
        VideoCodec::H264 => MFVideoFormat_H264,
        VideoCodec::Hevc => MFVideoFormat_HEVC,
    }
}

fn pair(high: u32, low: u32) -> u64 {
    u64::from(high) << 32 | u64::from(low)
}

/// Media Foundation counts in units of 100 nanoseconds.
pub(crate) fn ticks(time: Duration) -> i64 {
    (time.as_nanos() / 100) as i64
}

pub(crate) fn video_type(
    subtype: &GUID,
    format: &VideoFormat,
) -> Result<IMFMediaType, CapabilityError> {
    // SAFETY: a new media type, filled with plain attribute values.
    unsafe {
        let kind = MFCreateMediaType()?;
        kind.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
        kind.SetGUID(&MF_MT_SUBTYPE, subtype)?;
        kind.SetUINT64(&MF_MT_FRAME_SIZE, pair(format.width, format.height))?;
        kind.SetUINT64(&MF_MT_FRAME_RATE, pair(format.frames_per_second, 1))?;
        kind.SetUINT64(&MF_MT_PIXEL_ASPECT_RATIO, pair(1, 1))?;
        kind.SetUINT32(&MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive.0 as u32)?;
        // BT.709 with studio range: what the converter writes and players assume for HD.
        kind.SetUINT32(&MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709.0 as u32)?;
        kind.SetUINT32(&MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709.0 as u32)?;
        kind.SetUINT32(&MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709.0 as u32)?;
        kind.SetUINT32(&MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235.0 as u32)?;
        if *subtype == MFVideoFormat_H264 || *subtype == MFVideoFormat_HEVC {
            kind.SetUINT32(&MF_MT_AVG_BITRATE, format.bits_per_second)?;
            // HEVC is always Main, 8-bit: what every HEVC player and Windows decoder takes.
            let profile = if *subtype == MFVideoFormat_HEVC {
                eAVEncH265VProfile_Main_420_8.0
            } else {
                eAVEncH264VProfile_High.0
            };
            kind.SetUINT32(&MF_MT_MPEG2_PROFILE, profile as u32)?;
            if !format.sequence_header.is_empty() {
                kind.SetBlob(&MF_MT_MPEG_SEQUENCE_HEADER, &format.sequence_header)?;
            }
        }
        Ok(kind)
    }
}

pub(crate) fn encoded_frame(sample: &IMFSample) -> Result<EncodedFrame, CapabilityError> {
    // SAFETY: the locked pointer is valid for `length` bytes until Unlock.
    unsafe {
        let buffer = sample.ConvertToContiguousBuffer()?;
        let mut start = std::ptr::null_mut();
        let mut length = 0;
        buffer.Lock(&mut start, None, Some(&mut length))?;
        let data = std::slice::from_raw_parts(start, length as usize).to_vec();
        buffer.Unlock()?;
        Ok(EncodedFrame {
            time: Duration::from_nanos(sample.GetSampleTime()?.unsigned_abs() * 100),
            keyframe: sample
                .GetUINT32(&MFSampleExtension_CleanPoint)
                .is_ok_and(|v| v != 0),
            data,
        })
    }
}

pub(crate) fn sequence_header(
    transform: &IMFTransform,
    configured: &VideoFormat,
) -> Result<VideoFormat, CapabilityError> {
    let mut format = configured.clone();
    // SAFETY: the blob is allocated by Windows, copied once and freed.
    unsafe {
        let current = transform.GetOutputCurrentType(0)?;
        let mut start = std::ptr::null_mut();
        let mut length = 0;
        if current
            .GetAllocatedBlob(&MF_MT_MPEG_SEQUENCE_HEADER, &mut start, &mut length)
            .is_ok()
        {
            format.sequence_header = std::slice::from_raw_parts(start, length as usize).to_vec();
            CoTaskMemFree(Some(start.cast()));
        }
    }
    Ok(format)
}

/// Settings every encoder is asked for. Each is optional on some drivers.
pub(crate) fn tune(transform: &IMFTransform, format: &VideoFormat) {
    let Ok(codec) = transform.cast::<ICodecAPI>() else {
        return;
    };
    // SAFETY: each value is a plain number or flag read during the call.
    unsafe {
        // No B-frames keeps decode order equal to time order.
        let _ = codec.SetValue(&CODECAPI_AVLowLatencyMode, &VARIANT::from(true));
        let gop = VARIANT::from(format.frames_per_second * format.tuning.keyframe_seconds);
        let _ = codec.SetValue(&CODECAPI_AVEncMPVGOPSize, &gop);
        // Without a rate mode some drivers spend far more than the requested bitrate. Variable
        // rate with a ceiling saves bits on still scenes; where the encoder refuses it, or when
        // the user asked for steady, constant.
        let mode = |mode: i32| VARIANT::from(mode as u32);
        let variable = format.tuning.rate_control == RateControl::Variable
            && codec
                .SetValue(
                    &CODECAPI_AVEncCommonRateControlMode,
                    &mode(eAVEncCommonRateControlMode_PeakConstrainedVBR.0),
                )
                .is_ok();
        if variable {
            let peak = VARIANT::from(format.bits_per_second / 2 * 3);
            let _ = codec.SetValue(&CODECAPI_AVEncCommonMaxBitRate, &peak);
        } else {
            let _ = codec.SetValue(
                &CODECAPI_AVEncCommonRateControlMode,
                &mode(eAVEncCommonRateControlMode_CBR.0),
            );
        }
        let bits = VARIANT::from(format.bits_per_second);
        let _ = codec.SetValue(&CODECAPI_AVEncCommonMeanBitRate, &bits);
    }
}

pub struct HardwareEncoder {
    transform: IMFTransform,
    events: IMFMediaEventGenerator,
    /// Keeps the device manager alive for as long as the transform uses it.
    _manager: IMFDXGIDeviceManager,
    format: VideoFormat,
    /// Input requests the encoder has made and not yet been given a frame for.
    wanted: u32,
    pub name: String,
}

impl HardwareEncoder {
    /// Opens the first hardware encoder of `format.codec` that accepts `device`. Media Foundation must be started.
    pub fn new(device: &ID3D11Device, format: VideoFormat) -> Result<Self, CapabilityError> {
        let mut token = 0;
        let mut manager = None;
        // SAFETY: valid output pointers; the manager is bound to a live device.
        let manager = unsafe {
            MFCreateDXGIDeviceManager(&mut token, &mut manager)?;
            let manager = manager.ok_or_else(|| CapabilityError("no device manager".into()))?;
            manager.ResetDevice(device, token)?;
            manager
        };
        let mut refusals = Vec::new();
        for activate in crate::media_foundation::hardware_encoders(format.codec)? {
            let name = crate::media_foundation::friendly_name(&activate);
            match Self::open(&activate, &manager, &format) {
                Ok((transform, events)) => {
                    return Ok(Self {
                        transform,
                        events,
                        _manager: manager,
                        format,
                        wanted: 0,
                        name,
                    });
                }
                Err(error) => refusals.push(format!("{name}: {error}")),
            }
        }
        Err(CapabilityError(format!(
            "no hardware encoder accepted this device ({})",
            refusals.join("; ")
        )))
    }

    fn open(
        activate: &IMFActivate,
        manager: &IMFDXGIDeviceManager,
        format: &VideoFormat,
    ) -> Result<(IMFTransform, IMFMediaEventGenerator), CapabilityError> {
        // SAFETY: standard asynchronous transform set-up. The manager pointer stays valid because
        // the caller keeps the manager for the transform's lifetime.
        unsafe {
            let transform: IMFTransform = activate.ActivateObject()?;
            transform
                .GetAttributes()?
                .SetUINT32(&MF_TRANSFORM_ASYNC_UNLOCK, 1)?;
            transform.ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, manager.as_raw() as usize)?;
            tune(&transform, format);
            transform.SetOutputType(0, &video_type(&subtype(format.codec), format)?, 0)?;
            transform.SetInputType(0, &video_type(&MFVideoFormat_NV12, format)?, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)?;
            let events = transform.cast()?;
            Ok((transform, events))
        }
    }

    pub fn ready(&self) -> bool {
        self.wanted > 0
    }

    /// Hands over one NV12 picture. Only call while [`Self::ready`].
    pub fn submit(
        &mut self,
        picture: &ID3D11Texture2D,
        time: Duration,
        duration: Duration,
    ) -> Result<(), CapabilityError> {
        // SAFETY: the sample takes its own reference to the texture.
        unsafe {
            let buffer = MFCreateDXGISurfaceBuffer(&ID3D11Texture2D::IID, picture, 0, false)?;
            let sample = MFCreateSample()?;
            sample.AddBuffer(&buffer)?;
            sample.SetSampleTime(ticks(time))?;
            sample.SetSampleDuration(ticks(duration))?;
            self.transform.ProcessInput(0, &sample, 0)?;
        }
        self.wanted -= 1;
        Ok(())
    }

    /// Handles whatever the encoder has to report, without waiting.
    pub fn poll(&mut self, output: &mut Vec<EncodedFrame>) -> Result<(), CapabilityError> {
        loop {
            // SAFETY: reading the transform's own event queue.
            let event = match unsafe { self.events.GetEvent(MF_EVENT_FLAG_NO_WAIT) } {
                Ok(event) => event,
                Err(error) if error.code() == MF_E_NO_EVENTS_AVAILABLE => return Ok(()),
                Err(error) => return Err(error.into()),
            };
            // SAFETY: a live event.
            let kind = unsafe {
                event.GetStatus()?.ok()?;
                event.GetType()?
            };
            if kind == METransformNeedInput.0 as u32 {
                self.wanted += 1;
            } else if kind == METransformHaveOutput.0 as u32 {
                self.collect(output)?;
            }
        }
    }

    /// Asks the encoder for the frames it still holds and waits for them (a few seconds at
    /// most). The encoder takes no more pictures afterwards.
    pub fn finish(&mut self, output: &mut Vec<EncodedFrame>) -> Result<(), CapabilityError> {
        // SAFETY: a plain message to the transform that owns this state.
        unsafe {
            self.transform
                .ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)?
        };
        let until = std::time::Instant::now() + Duration::from_secs(10);
        loop {
            // SAFETY: reading the transform's own event queue.
            let event = match unsafe { self.events.GetEvent(MF_EVENT_FLAG_NO_WAIT) } {
                Ok(event) => event,
                Err(error) if error.code() == MF_E_NO_EVENTS_AVAILABLE => {
                    if std::time::Instant::now() > until {
                        return Err(CapabilityError("the encoder did not finish".into()));
                    }
                    std::thread::sleep(Duration::from_millis(2));
                    continue;
                }
                Err(error) => return Err(error.into()),
            };
            // SAFETY: a live event.
            let kind = unsafe {
                event.GetStatus()?.ok()?;
                event.GetType()?
            };
            if kind == METransformHaveOutput.0 as u32 {
                self.collect(output)?;
            } else if kind == METransformDrainComplete.0 as u32 {
                return Ok(());
            }
        }
    }

    fn collect(&mut self, output: &mut Vec<EncodedFrame>) -> Result<(), CapabilityError> {
        let mut buffers = [MFT_OUTPUT_DATA_BUFFER::default()];
        let mut status = 0;
        // SAFETY: hardware transforms allocate the output sample. Both references the call may
        // return are taken out of the structure so they are released exactly once.
        let (result, sample) = unsafe {
            let result = self.transform.ProcessOutput(0, &mut buffers, &mut status);
            let sample = ManuallyDrop::take(&mut buffers[0].pSample);
            drop(ManuallyDrop::take(&mut buffers[0].pEvents));
            (result, sample)
        };
        match result {
            Err(error) if error.code() == MF_E_TRANSFORM_STREAM_CHANGE => {
                // SAFETY: accepting the type the encoder now proposes.
                unsafe {
                    let proposed = self.transform.GetOutputAvailableType(0, 0)?;
                    self.transform.SetOutputType(0, &proposed, 0)?;
                }
                return Ok(());
            }
            other => other?,
        }
        let sample = sample.ok_or_else(|| CapabilityError("the encoder gave no sample".into()))?;
        output.push(encoded_frame(&sample)?);
        Ok(())
    }

    /// The format including the sequence header, which exists once output has started.
    pub fn format(&self) -> Result<VideoFormat, CapabilityError> {
        sequence_header(&self.transform, &self.format)
    }
}

impl Drop for HardwareEncoder {
    fn drop(&mut self) {
        // SAFETY: ending the stream and releasing the hardware encoder.
        unsafe {
            let _ = self
                .transform
                .ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            if let Ok(shutdown) = self.transform.cast::<IMFShutdown>() {
                let _ = shutdown.Shutdown();
            }
        }
    }
}
