//! The clip editor's engine: what a clip holds, a preview of one track, and a new clip made from
//! parts of an old one. The original is never changed.

mod copy;
mod details;
mod preview;
mod share;
mod sound;

pub use copy::export_edit;
pub use details::{ClipDetails, clip_details};
pub use preview::{TrackPreview, track_preview};

use crate::CapabilityError;
use crate::encoder::ticks;
use naddle_core::{ClipTrack, read_info, track_layout};
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows::core::{GUID, HSTRING};

pub(crate) fn cancelled(cancel: &AtomicBool) -> Result<(), CapabilityError> {
    if cancel.load(Ordering::Relaxed) {
        Err(CapabilityError("cancelled".into()))
    } else {
        Ok(())
    }
}

/// An opened clip and which of its streams are picture and which are sound.
pub(crate) struct Source {
    pub reader: IMFSourceReader,
    /// The stored type of every stream, in the reader's order.
    pub types: Vec<IMFMediaType>,
    pub video: usize,
    /// Sound streams in file order (not the reader's): the mix first when the clip has one.
    pub sound: Vec<usize>,
    pub has_mix: bool,
    pub tracks: Vec<ClipTrack>,
}

impl Source {
    pub fn open(clip: &Path) -> Result<Self, CapabilityError> {
        Self::open_with(clip, None)
    }

    /// `attributes` configure the reader (a Direct3D device for decoding on the graphics card).
    pub fn open_with(
        clip: &Path,
        attributes: Option<&IMFAttributes>,
    ) -> Result<Self, CapabilityError> {
        // SAFETY: the reader lives on this thread; the calls take only valid local pointers.
        unsafe {
            let reader = MFCreateSourceReaderFromURL(&HSTRING::from(clip), attributes)?;
            let mut types: Vec<IMFMediaType> = Vec::new();
            while let Ok(kind) = reader.GetNativeMediaType(types.len() as u32, 0) {
                types.push(kind);
            }
            let major = |kind: &IMFMediaType| kind.GetGUID(&MF_MT_MAJOR_TYPE).ok();
            let mut order: Vec<usize> = (0..types.len()).collect();
            // Windows lists the streams of an MP4 last to first (found by decoding tones: the
            // track the file calls first comes out last). Naddle writes the picture first, so a
            // picture that comes last says the list is reversed.
            if order.len() > 1 && major(&types[order.len() - 1]) == Some(MFMediaType_Video) {
                order.reverse();
            }
            let video = *order
                .iter()
                .find(|&&n| major(&types[n]) == Some(MFMediaType_Video))
                .ok_or_else(|| CapabilityError("the clip has no video".into()))?;
            let sound: Vec<usize> = order
                .into_iter()
                .filter(|&n| major(&types[n]) == Some(MFMediaType_Audio))
                .collect();
            let (has_mix, tracks) = track_layout(sound.len(), &read_info(clip).tracks);
            Ok(Self {
                reader,
                types,
                video,
                sound,
                has_mix,
                tracks,
            })
        }
    }

    /// Delivers only these streams. `compressed` streams keep their stored type, so their samples
    /// are the file's own packets; the others are decoded to 48 kHz stereo PCM.
    pub fn select(&self, streams: &[usize], compressed: bool) -> Result<(), CapabilityError> {
        // SAFETY: valid stream numbers on this thread's reader.
        unsafe {
            self.reader
                .SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS.0 as u32, false)?;
            for &stream in streams {
                self.reader.SetStreamSelection(stream as u32, true)?;
                if compressed {
                    self.reader
                        .SetCurrentMediaType(stream as u32, None, &self.types[stream])?;
                } else {
                    self.reader.SetCurrentMediaType(
                        stream as u32,
                        None,
                        &crate::aac::pcm_type()?,
                    )?;
                }
            }
        }
        Ok(())
    }

    /// Length in seconds as the file states it, if it does.
    pub fn duration(&self) -> Option<f64> {
        // SAFETY: a plain attribute read on this thread's reader.
        let value = unsafe {
            self.reader
                .GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE.0 as u32, &MF_PD_DURATION)
                .ok()?
        };
        u64::try_from(&value)
            .ok()
            .filter(|&ticks| ticks > 0)
            .map(|ticks| ticks as f64 / 1e7)
    }

    /// Moves every selected stream to the packet at or before `time` (100 ns units).
    pub fn seek(&self, time: i64) -> Result<(), CapabilityError> {
        // SAFETY: a seek with a valid position on this thread's reader.
        unsafe {
            self.reader
                .SetCurrentPosition(&GUID::zeroed(), &PROPVARIANT::from(time.max(0)))?;
        }
        Ok(())
    }

    /// Where the picture that stands alone at or before `time` starts. Windows seeks a fragmented
    /// file (a recorded session) to the start of a fragment, which may be a picture that needs
    /// earlier ones, so the packets say. The picture stream must be selected as stored.
    pub fn keyframe_before(&self, time: i64) -> Result<Option<i64>, CapabilityError> {
        let mut from = time;
        loop {
            self.seek(from)?;
            let (mut first, mut found) = (None, None);
            while let Some((at, sample)) = self.read(self.video)? {
                if at > time && first.is_some() {
                    break;
                }
                first.get_or_insert(at);
                if self.stands_alone(&sample)? {
                    found = Some(at);
                }
            }
            match first {
                Some(first) if found.is_none() && first > 0 && first <= from => from = first - 1,
                _ => return Ok(found.or(first)),
            }
        }
    }

    /// Says in a picture that is copied whether it stands alone. What the reader said is wrong for
    /// a recorded session, and players would then seek to pictures they cannot show.
    pub fn mark_keyframe(&self, sample: &IMFSample) -> Result<(), CapabilityError> {
        let alone = self.stands_alone(sample)?;
        // SAFETY: the sample is live on this thread.
        unsafe { sample.SetUINT32(&MFSampleExtension_CleanPoint, u32::from(alone))? };
        Ok(())
    }

    /// Whether a stored picture can be shown without earlier ones, read from the packet itself:
    /// Windows also marks the first picture of every fragment as one.
    pub fn stands_alone(&self, sample: &IMFSample) -> Result<bool, CapabilityError> {
        // SAFETY: the buffer is locked until the matching unlock and read only within its length.
        unsafe {
            let hevc = match self.types[self.video].GetGUID(&MF_MT_SUBTYPE)? {
                kind if kind == MFVideoFormat_H264 => false,
                kind if kind == MFVideoFormat_HEVC => true,
                _ => return Ok(sample.GetUINT32(&MFSampleExtension_CleanPoint).unwrap_or(0) == 1),
            };
            let buffer = sample.ConvertToContiguousBuffer()?;
            let (mut start, mut length) = (std::ptr::null_mut(), 0);
            buffer.Lock(&mut start, None, Some(&mut length))?;
            let alone = is_keyframe(std::slice::from_raw_parts(start, length as usize), hevc);
            buffer.Unlock()?;
            Ok(alone)
        }
    }

    /// The next sample of a stream and its time, or `None` at the end of the file. A stream with
    /// nothing at the moment is waited for.
    pub fn read(&self, stream: usize) -> Result<Option<(i64, IMFSample)>, CapabilityError> {
        loop {
            let (mut flags, mut time, mut sample) = (0, 0i64, None);
            // SAFETY: every output pointer is a valid local that outlives the call.
            unsafe {
                self.reader.ReadSample(
                    stream as u32,
                    0,
                    None,
                    Some(&mut flags),
                    Some(&mut time),
                    Some(&mut sample),
                )?;
            }
            if flags & MF_SOURCE_READERF_ERROR.0 as u32 != 0 {
                return Err(CapabilityError("the clip could not be read".into()));
            }
            if let Some(sample) = sample {
                return Ok(Some((time, sample)));
            }
            if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                return Ok(None);
            }
        }
    }
}

/// Looks at the first slice of an Annex B picture: an IDR picture in H.264, a random access one in
/// HEVC.
fn is_keyframe(packet: &[u8], hevc: bool) -> bool {
    for (n, code) in packet.windows(3).enumerate() {
        if code != [0, 0, 1] {
            continue;
        }
        let Some(&header) = packet.get(n + 3) else {
            return false;
        };
        let (kind, slices, keys) = if hevc {
            (header >> 1 & 0x3F, 0..=31, 16..=23)
        } else {
            (header & 0x1F, 1..=5, 5..=5)
        };
        if slices.contains(&kind) {
            return keys.contains(&kind);
        }
    }
    false
}

/// Where a clip's sound tracks are: whether it has a mix, and the channels in file order.
pub fn sound_layout(clip: &Path) -> Result<(bool, Vec<ClipTrack>), CapabilityError> {
    let _started = crate::media_foundation::MediaFoundation::start()?;
    let source = Source::open(clip)?;
    Ok((source.has_mix, source.tracks.clone()))
}

pub(crate) fn seconds_to_ticks(seconds: f64) -> i64 {
    ticks(Duration::from_secs_f64(seconds.max(0.0)))
}

#[cfg(test)]
mod share_tests;
#[cfg(test)]
mod tests;
