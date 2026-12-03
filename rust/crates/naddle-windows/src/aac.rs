//! Live AAC-LC encoding through the Media Foundation encoder: the replay buffer holds compressed
//! packets, so saving a clip encodes no audio.

use crate::CapabilityError;
use crate::mp4::{BLOCK_BYTES, CHANNELS, SAMPLE_RATE};
use naddle_core::{Assembler, AudioPacket, ChannelId, ChannelMix, FRAME_SAMPLES, Track};
use std::mem::ManuallyDrop;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::{CLSCTX_INPROC_SERVER, CoCreateInstance, CoTaskMemFree};

/// 192 kbit/s.
const AAC_BYTES_PER_SECOND: u32 = 24_000;
const PCM_BYTES_PER_SECOND: u32 = SAMPLE_RATE * BLOCK_BYTES;
/// How many samples later than its input the encoder's sound appears when decoded. Windows'
/// encoder measures zero (the click test in `mp4.rs`, decoded by Media Foundation and ffmpeg); if a
/// Windows version differs, that test fails and this is the knob: packets are stamped this much
/// earlier so that sound and picture line up.
const DELAY_SAMPLES: u64 = 0;

pub(crate) fn pcm_type() -> Result<IMFMediaType, CapabilityError> {
    // SAFETY: a new media type, filled with plain attribute values.
    unsafe {
        let kind = MFCreateMediaType()?;
        kind.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Audio)?;
        kind.SetGUID(&MF_MT_SUBTYPE, &MFAudioFormat_PCM)?;
        kind.SetUINT32(&MF_MT_AUDIO_BITS_PER_SAMPLE, 16)?;
        kind.SetUINT32(&MF_MT_AUDIO_SAMPLES_PER_SECOND, SAMPLE_RATE)?;
        kind.SetUINT32(&MF_MT_AUDIO_NUM_CHANNELS, CHANNELS)?;
        kind.SetUINT32(&MF_MT_AUDIO_AVG_BYTES_PER_SECOND, PCM_BYTES_PER_SECOND)?;
        kind.SetUINT32(&MF_MT_AUDIO_BLOCK_ALIGNMENT, BLOCK_BYTES)?;
        Ok(kind)
    }
}

/// The AAC stream type. `user_data` is the encoder's own decoder configuration; the file needs
/// it to describe the stream.
pub(crate) fn aac_type(user_data: Option<&[u8]>) -> Result<IMFMediaType, CapabilityError> {
    // SAFETY: a new media type, filled with plain attribute values.
    unsafe {
        let kind = MFCreateMediaType()?;
        kind.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Audio)?;
        kind.SetGUID(&MF_MT_SUBTYPE, &MFAudioFormat_AAC)?;
        kind.SetUINT32(&MF_MT_AUDIO_BITS_PER_SAMPLE, 16)?;
        kind.SetUINT32(&MF_MT_AUDIO_SAMPLES_PER_SECOND, SAMPLE_RATE)?;
        kind.SetUINT32(&MF_MT_AUDIO_NUM_CHANNELS, CHANNELS)?;
        kind.SetUINT32(&MF_MT_AUDIO_AVG_BYTES_PER_SECOND, AAC_BYTES_PER_SECOND)?;
        // Raw AAC, level 2 AAC-LC.
        kind.SetUINT32(&MF_MT_AAC_PAYLOAD_TYPE, 0)?;
        kind.SetUINT32(&MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29)?;
        if let Some(data) = user_data {
            kind.SetBlob(&MF_MT_USER_DATA, data)?;
        }
        Ok(kind)
    }
}

pub(crate) struct AacEncoder {
    transform: IMFTransform,
    /// Samples given so far, for sample times.
    given: u64,
    /// Packets produced so far.
    packets: u64,
    /// One bit per recent frame given, set when it held real sound.
    recent: u8,
}

impl AacEncoder {
    pub(crate) fn new() -> Result<Self, CapabilityError> {
        // SAFETY: standard synchronous transform set-up.
        let transform: IMFTransform = unsafe {
            let transform: IMFTransform =
                CoCreateInstance(&AACMFTEncoder, None, CLSCTX_INPROC_SERVER)?;
            transform.SetOutputType(0, &aac_type(None)?, 0)?;
            transform.SetInputType(0, &pcm_type()?, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)?;
            transform.ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)?;
            transform
        };
        Ok(Self {
            transform,
            given: 0,
            packets: 0,
            recent: 0,
        })
    }

    /// The decoder configuration the encoder wrote into its output type.
    pub(crate) fn user_data(&self) -> Result<Vec<u8>, CapabilityError> {
        // SAFETY: the blob is allocated by Windows, copied once and freed.
        unsafe {
            let current = self.transform.GetOutputCurrentType(0)?;
            let mut start = std::ptr::null_mut();
            let mut length = 0;
            current.GetAllocatedBlob(&MF_MT_USER_DATA, &mut start, &mut length)?;
            let data = std::slice::from_raw_parts(start, length as usize).to_vec();
            CoTaskMemFree(Some(start.cast()));
            Ok(data)
        }
    }

    /// Takes one frame and returns whatever packets are ready, normally one.
    pub(crate) fn encode(&mut self, pcm: &[i16]) -> Result<Vec<Vec<u8>>, CapabilityError> {
        let bytes: Vec<u8> = pcm.iter().flat_map(|s| s.to_le_bytes()).collect();
        // SAFETY: the buffer is created for exactly these bytes and written while locked.
        unsafe {
            let buffer = MFCreateMemoryBuffer(bytes.len() as u32)?;
            let mut start = std::ptr::null_mut();
            buffer.Lock(&mut start, None, None)?;
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), start, bytes.len());
            buffer.Unlock()?;
            buffer.SetCurrentLength(bytes.len() as u32)?;
            let sample = MFCreateSample()?;
            sample.AddBuffer(&buffer)?;
            let time = Duration::from_nanos(self.given * 1_000_000_000 / u64::from(SAMPLE_RATE));
            sample.SetSampleTime((time.as_nanos() / 100) as i64)?;
            sample.SetSampleDuration(213_333)?;
            self.transform.ProcessInput(0, &sample, 0)?;
        }
        self.given += (pcm.len() / 2) as u64;
        let mut out = Vec::new();
        while let Some(packet) = self.collect()? {
            out.push(packet);
        }
        Ok(out)
    }

    /// Asks for the packets still held inside the encoder. The encoder is done after this.
    pub(crate) fn finish(&mut self) -> Result<Vec<Vec<u8>>, CapabilityError> {
        // SAFETY: a plain message to the transform that owns this state.
        unsafe {
            self.transform
                .ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)?
        };
        let mut out = Vec::new();
        while let Some(packet) = self.collect()? {
            out.push(packet);
        }
        Ok(out)
    }

    fn collect(&mut self) -> Result<Option<Vec<u8>>, CapabilityError> {
        // SAFETY: the output sample is allocated at the size the encoder asks for, and both
        // references in the structure are released exactly once.
        let (result, sample) = unsafe {
            let size = self.transform.GetOutputStreamInfo(0)?.cbSize;
            let sample = MFCreateSample()?;
            sample.AddBuffer(&MFCreateMemoryBuffer(size.max(4096))?)?;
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
            Err(error) if error.code() == MF_E_TRANSFORM_NEED_MORE_INPUT => return Ok(None),
            other => other?,
        }
        let sample = sample.ok_or_else(|| CapabilityError("the encoder gave no sample".into()))?;
        // SAFETY: the locked pointer is valid for `length` bytes until Unlock.
        unsafe {
            let buffer = sample.ConvertToContiguousBuffer()?;
            let mut start = std::ptr::null_mut();
            let mut length = 0;
            buffer.Lock(&mut start, None, Some(&mut length))?;
            let data = std::slice::from_raw_parts(start, length as usize).to_vec();
            buffer.Unlock()?;
            Ok(Some(data))
        }
    }
}

/// Assembles each channel's sound on the common grid and compresses every track, the mix included.
pub(crate) struct AudioPipeline {
    assembler: Assembler,
    encoders: Vec<(Track, AacEncoder)>,
    /// Describes the packets to the file; the same for every track.
    pub user_data: Vec<u8>,
}

impl AudioPipeline {
    /// Media Foundation must be started. Fails if Windows has no AAC encoder.
    pub fn new(channels: &[ChannelMix]) -> Result<Self, CapabilityError> {
        let mut tracks: Vec<Track> = (0..channels.len())
            .map(|n| Track::Channel(ChannelId(n as u8)))
            .collect();
        if channels.len() > 1 {
            tracks.insert(0, Track::Mix);
        }
        let encoders = tracks
            .into_iter()
            .map(|track| Ok((track, AacEncoder::new()?)))
            .collect::<Result<Vec<_>, CapabilityError>>()?;
        let user_data = encoders
            .first()
            .map(|(_, encoder)| encoder.user_data())
            .transpose()?
            .unwrap_or_default();
        Ok(Self {
            assembler: Assembler::new(channels),
            encoders,
            user_data,
        })
    }

    /// `start` is on the replay clock.
    pub fn push(&mut self, channel: ChannelId, start: Duration, pcm: &[i16]) {
        self.assembler.push(channel, start, pcm);
    }

    /// Applies new settings to the same channels, without a restart.
    pub fn set_channels(&mut self, channels: &[ChannelMix]) {
        self.assembler.set_channels(channels);
    }

    /// Compresses everything complete as of `now` (replay clock) into packets for the buffer.
    pub fn advance(&mut self, now: Duration) -> Result<Vec<AudioPacket>, CapabilityError> {
        let mut out = Vec::new();
        for frame in self.assembler.advance(now) {
            let Some((_, encoder)) = self.encoders.iter_mut().find(|(t, _)| *t == frame.track)
            else {
                continue;
            };
            encoder.recent = (encoder.recent << 1 | u8::from(frame.live)) & 0b111;
            for data in encoder.encode(&frame.pcm)? {
                let n = encoder.packets;
                encoder.packets += 1;
                // The packet whose sound belongs here comes out DELAY_SAMPLES of sound later. One
                // that would start before time zero can never be in a clip.
                let Some(first) = (n * FRAME_SAMPLES as u64).checked_sub(DELAY_SAMPLES) else {
                    continue;
                };
                out.push(AudioPacket {
                    track: frame.track,
                    live: frame.track == Track::Mix || encoder.recent != 0,
                    start: Duration::from_nanos(first * 1_000_000_000 / u64::from(SAMPLE_RATE)),
                    duration: Duration::from_nanos(
                        FRAME_SAMPLES as u64 * 1_000_000_000 / u64::from(SAMPLE_RATE),
                    ),
                    data: data.into(),
                });
            }
        }
        Ok(out)
    }
}
