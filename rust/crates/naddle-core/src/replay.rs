//! The rolling replay window. Saving takes shared references, so capture never waits.

use crate::AudioRoute;
use std::collections::{BTreeSet, VecDeque};
use std::sync::Arc;
use std::time::Duration;

/// One encoded picture, timed on the replay clock.
#[derive(Debug, PartialEq, Eq)]
pub struct VideoFrame {
    pub start: Duration,
    pub duration: Duration,
    /// Decodable on its own, so a clip may begin here.
    pub keyframe: bool,
    pub data: Vec<u8>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AudioPacket {
    pub route: AudioRoute,
    pub start: Duration,
    pub duration: Duration,
    pub data: Vec<u8>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ReplayError {
    Empty,
    /// Too many saves are still being written.
    Busy,
    OutOfOrder,
}

/// Everything needed to write one clip. Times are still on the replay clock; subtract `zero`.
#[derive(Debug)]
pub struct ClipJob {
    pub id: u64,
    pub zero: Duration,
    pub video: Vec<Arc<VideoFrame>>,
    pub audio: Vec<Arc<AudioPacket>>,
}

pub struct ReplayBuffer {
    retention: Duration,
    maximum_jobs: usize,
    video: VecDeque<Arc<VideoFrame>>,
    audio: VecDeque<Arc<AudioPacket>>,
    jobs: BTreeSet<u64>,
    next_job: u64,
}

impl ReplayBuffer {
    pub fn new(retention: Duration, maximum_jobs: usize) -> Self {
        Self {
            retention,
            maximum_jobs,
            video: VecDeque::new(),
            audio: VecDeque::new(),
            jobs: BTreeSet::new(),
            next_job: 0,
        }
    }

    /// The length of video held.
    pub fn span(&self) -> Duration {
        match (self.video.front(), self.video.back()) {
            (Some(first), Some(last)) => last.start + last.duration - first.start,
            _ => Duration::ZERO,
        }
    }

    /// The buffer always begins on a keyframe; frames before the first one are ignored.
    pub fn push_video(&mut self, frame: VideoFrame) -> Result<(), ReplayError> {
        if self
            .video
            .back()
            .is_some_and(|last| frame.start <= last.start)
        {
            return Err(ReplayError::OutOfOrder);
        }
        if self.video.is_empty() && !frame.keyframe {
            return Ok(());
        }
        let keyframe = frame.keyframe;
        let horizon = (frame.start + frame.duration).saturating_sub(self.retention);
        self.video.push_back(Arc::new(frame));
        if keyframe {
            self.evict(horizon);
        }
        Ok(())
    }

    /// Drops whole groups of pictures that the retention window no longer needs.
    fn evict(&mut self, horizon: Duration) {
        let Some(keep) = self
            .video
            .iter()
            .rposition(|frame| frame.keyframe && frame.start <= horizon)
        else {
            return;
        };
        self.video.drain(..keep);
        let oldest = self.video[0].start;
        self.audio
            .retain(|packet| packet.start + packet.duration > oldest);
    }

    /// Capture-clock stamps jitter by a fraction of a buffer, so a packet never starts before the
    /// previous one on its route ends. Real gaps are preserved.
    pub fn push_audio(&mut self, mut packet: AudioPacket) {
        if let Some(previous) = self.audio.iter().rev().find(|p| p.route == packet.route) {
            packet.start = packet.start.max(previous.start + previous.duration);
        }
        self.audio.push_back(Arc::new(packet));
    }

    /// Freezes at least the last `window`, from the keyframe that covers its start.
    pub fn save_last(&mut self, window: Duration) -> Result<ClipJob, ReplayError> {
        if self.jobs.len() >= self.maximum_jobs {
            return Err(ReplayError::Busy);
        }
        let newest = self.video.back().ok_or(ReplayError::Empty)?;
        let cutoff = (newest.start + newest.duration).saturating_sub(window);
        let first = self
            .video
            .iter()
            .rposition(|frame| frame.keyframe && frame.start <= cutoff)
            .unwrap_or(0);
        let zero = self.video[first].start;
        let id = self.next_job;
        self.next_job += 1;
        self.jobs.insert(id);
        Ok(ClipJob {
            id,
            zero,
            video: self.video.range(first..).cloned().collect(),
            // Audio may not precede the first video frame.
            audio: self
                .audio
                .iter()
                .filter(|packet| packet.start >= zero)
                .cloned()
                .collect(),
        })
    }

    pub fn finished(&mut self, job: u64) {
        self.jobs.remove(&job);
    }
}

/// One route's packets on a timeline starting at `zero`, with every gap filled with silence.
/// Encoders join packets end to end, so an unfilled gap would shift later sound earlier.
/// `bytes_per_second` and `block` describe the PCM format.
pub fn continuous_audio(
    packets: &[Arc<AudioPacket>],
    route: AudioRoute,
    zero: Duration,
    bytes_per_second: u32,
    block: usize,
) -> Vec<u8> {
    let mut pcm = Vec::new();
    for packet in packets.iter().filter(|packet| packet.route == route) {
        let offset = packet.start.saturating_sub(zero).as_nanos();
        let wanted =
            (offset * u128::from(bytes_per_second) / 1_000_000_000) as usize / block * block;
        // Rounding leaves at most one block of difference between contiguous packets.
        if wanted > pcm.len() + block {
            pcm.resize(wanted, 0);
        }
        pcm.extend_from_slice(&packet.data);
    }
    pcm
}

/// Adds 16-bit tracks into one, clamping instead of wrapping when loud sounds overlap.
pub fn mix_pcm(tracks: &[Vec<u8>]) -> Vec<u8> {
    let length = tracks.iter().map(Vec::len).max().unwrap_or(0) / 2 * 2;
    let mut mixed = Vec::with_capacity(length);
    for at in (0..length).step_by(2) {
        let sum: i32 = tracks
            .iter()
            .filter_map(|track| track.get(at..at + 2))
            .map(|pair| i32::from(i16::from_le_bytes([pair[0], pair[1]])))
            .sum();
        let sample = sum.clamp(i16::MIN.into(), i16::MAX.into()) as i16;
        mixed.extend_from_slice(&sample.to_le_bytes());
    }
    mixed
}
