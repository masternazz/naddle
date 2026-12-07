//! Decoded sound for the editor: one lane per track, read in step, with the voice clean-up
//! applied on the way. Nothing here holds more than a second or two of sound.

use super::Source;
use crate::CapabilityError;
use naddle_core::{Downmix, TrackEdit, VoiceChain, VoiceSettings};
use std::collections::VecDeque;
use windows::Win32::Media::MediaFoundation::IMFSample;

pub(crate) const RATE: i64 = 48_000;
/// Sound before the start of a part that goes through the voice chain first, so the chain is
/// warm and a cut does not begin with it settling.
const WARM_UP: i64 = RATE / 2;
/// Seek this far before what is wanted: the decoder needs the packet before to start cleanly.
const MARGIN: i64 = RATE / 10;
/// Timestamps wander by a frame or two; that many frames is the same moment.
const JITTER: i64 = 2;

/// One track as 48 kHz stereo frames laid on the clip's own clock. Frames are asked for in
/// rising order.
struct Lane {
    stream: usize,
    buffer: VecDeque<i16>,
    /// Clock position of the first buffered frame.
    start: i64,
    done: bool,
}

impl Lane {
    fn end(&self) -> i64 {
        self.start + (self.buffer.len() / 2) as i64
    }

    fn reset(&mut self, at: i64) {
        self.buffer.clear();
        self.start = at;
        self.done = false;
    }

    /// Reads one decoded sample and places it by its time: a gap becomes silence, an overlap is
    /// dropped, so a lane always holds a continuous stretch.
    fn pull(&mut self, source: &Source) -> Result<(), CapabilityError> {
        let Some((time, sample)) = source.read(self.stream)? else {
            self.done = true;
            return Ok(());
        };
        let at = (time * RATE + 5_000_000) / 10_000_000;
        let pcm = samples(&sample)?;
        let behind = self.end() - at;
        let skip = if behind > JITTER { behind as usize } else { 0 };
        if behind < -JITTER {
            self.buffer
                .extend(std::iter::repeat_n(0, (-behind) as usize * 2));
        }
        if skip * 2 < pcm.len() {
            self.buffer.extend(&pcm[skip * 2..]);
        }
        Ok(())
    }

    /// `count` frames from `from`, silent past the end of the track, and how many were real.
    fn take(
        &mut self,
        source: &Source,
        from: i64,
        count: usize,
    ) -> Result<(Vec<i16>, usize), CapabilityError> {
        while !self.done && self.end() < from + count as i64 {
            self.pull(source)?;
        }
        let drop = ((from - self.start).max(0) as usize).min(self.buffer.len() / 2);
        self.buffer.drain(..drop * 2);
        self.start += drop as i64;
        // Nothing real is left before `from`: the track ended.
        self.start = self.start.max(from);
        let real = count.min(self.buffer.len() / 2);
        let mut out: Vec<i16> = self.buffer.drain(..real * 2).collect();
        self.start += real as i64;
        out.resize(count * 2, 0);
        Ok((out, real))
    }
}

/// The decoded sample as 16-bit values.
fn samples(sample: &IMFSample) -> Result<Vec<i16>, CapabilityError> {
    // SAFETY: the locked pointer is valid for `length` bytes until Unlock.
    unsafe {
        let buffer = sample.ConvertToContiguousBuffer()?;
        let (mut start, mut length) = (std::ptr::null_mut(), 0);
        buffer.Lock(&mut start, None, Some(&mut length))?;
        let bytes = std::slice::from_raw_parts(start, length as usize);
        let pcm = bytes
            .chunks_exact(2)
            .map(|pair| i16::from_le_bytes([pair[0], pair[1]]))
            .collect();
        buffer.Unlock()?;
        Ok(pcm)
    }
}

/// One track on its way out: decoded, then cleaned up, made mono and balanced if asked. What comes
/// out is both the channel's own track and its part of the mix.
pub(crate) struct Stage {
    lane: Lane,
    voice: Option<Voice>,
    mono: Option<Downmix>,
    sides: [f32; 2],
}

struct Voice {
    chain: VoiceChain,
    /// Frames the chain puts in front of the sound.
    delay: i64,
}

fn voice_settings() -> VoiceSettings {
    VoiceSettings {
        noise_suppression: true,
        ..VoiceSettings::default()
    }
}

impl Stage {
    /// `stream` is the sound stream of the source. Of `edit` only the clean-up, mono and balance
    /// are used here; volume and mixing are the caller's.
    pub fn new(stream: usize, edit: &TrackEdit) -> Self {
        let voice = edit.clean_voice.then(|| {
            let chain = VoiceChain::new(&voice_settings());
            let delay = chain.delay_samples() as i64;
            Voice { chain, delay }
        });
        Self {
            lane: Lane {
                stream,
                buffer: VecDeque::new(),
                start: 0,
                done: false,
            },
            voice,
            mono: edit.mono.then(Downmix::default),
            sides: edit.side_gains(),
        }
    }

    /// Where the source must be sought to before `begin(from)`.
    pub fn seek_for(from: i64) -> i64 {
        (from - WARM_UP - MARGIN).max(0)
    }

    /// Starts at frame `from` of the clip. The source has been sought to `seek_for(from)`.
    pub fn begin(&mut self, source: &Source, from: i64) -> Result<(), CapabilityError> {
        let Some(voice) = &mut self.voice else {
            self.lane.reset(from);
            return Ok(());
        };
        // The chain delays the sound, so it is fed `delay` frames ahead of what is asked for.
        voice.chain = VoiceChain::new(&voice_settings());
        let warm = (from - WARM_UP).max(0);
        self.lane.reset(warm);
        let (mut pcm, _) = self
            .lane
            .take(source, warm, (from + voice.delay - warm) as usize)?;
        voice.chain.process(&mut pcm);
        Ok(())
    }

    /// Frames `at..at+count`, and how many of them are real sound.
    pub fn block(
        &mut self,
        source: &Source,
        at: i64,
        count: usize,
    ) -> Result<(Vec<i16>, usize), CapabilityError> {
        let (mut pcm, real) = match &mut self.voice {
            None => self.lane.take(source, at, count)?,
            Some(voice) => {
                let (mut pcm, real) = self.lane.take(source, at + voice.delay, count)?;
                voice.chain.process(&mut pcm);
                (pcm, count.min(real + voice.delay as usize))
            }
        };
        if let Some(downmix) = &mut self.mono {
            downmix.process(&mut pcm);
        }
        if self.sides != [1.0, 1.0] {
            for pair in pcm.chunks_exact_mut(2) {
                for (sample, gain) in pair.iter_mut().zip(self.sides) {
                    *sample = (f32::from(*sample) * gain).round() as i16;
                }
            }
        }
        Ok((pcm, real))
    }
}
