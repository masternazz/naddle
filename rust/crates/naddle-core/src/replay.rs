//! The rolling replay window. Saving takes shared references, so capture never waits.

use crate::Track;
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

/// One compressed audio packet, timed so that decoding puts its sound at the right place on the
/// replay clock.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AudioPacket {
    pub track: Track,
    /// False while the packet carries only gap-filling silence, so a route that never delivered
    /// anything in a clip gets no track.
    pub live: bool,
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
    /// Marker times on the replay clock, in the order they were added.
    markers: VecDeque<Duration>,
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
            markers: VecDeque::new(),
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
        // A marker goes with the first picture it points into.
        self.markers.retain(|at| *at >= oldest);
    }

    /// Marks `at` on the replay clock. Markers leave the buffer with the frames they point into.
    pub fn push_marker(&mut self, at: Duration) {
        self.markers.push_back(at);
    }

    /// Packets arrive in time order per track, already contiguous (see `Assembler`).
    pub fn push_audio(&mut self, packet: AudioPacket) {
        self.audio.push_back(Arc::new(packet));
    }

    /// Freezes at least the last `window`, from the keyframe that covers its start. The markers
    /// inside the clip come back as offsets from its `zero`.
    pub fn save_last(&mut self, window: Duration) -> Result<(ClipJob, Vec<Duration>), ReplayError> {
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
        let markers = self
            .markers
            .iter()
            .filter(|at| **at >= zero)
            .map(|at| *at - zero)
            .collect();
        let job = ClipJob {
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
        };
        Ok((job, markers))
    }

    pub fn finished(&mut self, job: u64) {
        self.jobs.remove(&job);
    }
}
