//! The rolling replay window. Saving takes shared references, so capture never waits.

use crate::AudioRoute;
use std::collections::{BTreeSet, VecDeque};
use std::sync::Arc;
use std::time::Duration;

/// Encoded video beginning on a keyframe, timed on the replay clock.
#[derive(Debug, PartialEq, Eq)]
pub struct Segment {
    pub start: Duration,
    pub duration: Duration,
    pub data: Vec<u8>,
}

#[derive(Debug, PartialEq, Eq)]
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
    pub video: Vec<Arc<Segment>>,
    pub audio: Vec<Arc<AudioPacket>>,
}

pub struct ReplayBuffer {
    retention: Duration,
    maximum_jobs: usize,
    video: VecDeque<Arc<Segment>>,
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

    pub fn push_video(&mut self, segment: Segment) -> Result<(), ReplayError> {
        if self
            .video
            .back()
            .is_some_and(|last| segment.start < last.start + last.duration)
        {
            return Err(ReplayError::OutOfOrder);
        }
        let horizon = (segment.start + segment.duration).saturating_sub(self.retention);
        self.video.push_back(Arc::new(segment));
        while self
            .video
            .front()
            .is_some_and(|old| old.start + old.duration <= horizon)
        {
            self.video.pop_front();
        }
        if let Some(oldest) = self.video.front().map(|segment| segment.start) {
            self.audio
                .retain(|packet| packet.start + packet.duration > oldest);
        }
        Ok(())
    }

    /// Capture-clock stamps jitter by a fraction of a buffer, so a packet never starts before the
    /// previous one on its route ends. Real gaps are preserved.
    pub fn push_audio(&mut self, mut packet: AudioPacket) {
        if let Some(previous) = self.audio.iter().rev().find(|p| p.route == packet.route) {
            packet.start = packet.start.max(previous.start + previous.duration);
        }
        self.audio.push_back(Arc::new(packet));
    }

    /// Freezes at least the last `window`, from the segment that covers its start.
    pub fn save_last(&mut self, window: Duration) -> Result<ClipJob, ReplayError> {
        if self.jobs.len() >= self.maximum_jobs {
            return Err(ReplayError::Busy);
        }
        let newest = self.video.back().ok_or(ReplayError::Empty)?;
        let cutoff = (newest.start + newest.duration).saturating_sub(window);
        let first = self
            .video
            .iter()
            .rposition(|segment| segment.start <= cutoff)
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
