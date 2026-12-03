//! The rolling replay window. Saving takes shared references, so capture never waits.

use crate::{Payload, Track};
use std::collections::{BTreeSet, VecDeque};
use std::sync::Arc;
use std::time::Duration;

/// One encoded picture, timed on the replay clock.
#[derive(Debug)]
pub struct VideoFrame {
    pub start: Duration,
    pub duration: Duration,
    /// Decodable on its own, so a clip may begin here.
    pub keyframe: bool,
    pub data: Payload,
}

/// One compressed audio packet, timed so that decoding puts its sound at the right place on the
/// replay clock.
#[derive(Clone, Debug)]
pub struct AudioPacket {
    pub track: Track,
    /// False while the packet carries only gap-filling silence, so a route that never delivered
    /// anything in a clip gets no track.
    pub live: bool,
    pub start: Duration,
    pub duration: Duration,
    pub data: Payload,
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
    /// The most packet bytes held in memory; older groups of pictures go beyond it.
    memory_limit: u64,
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
            memory_limit: u64::MAX,
            video: VecDeque::new(),
            audio: VecDeque::new(),
            markers: VecDeque::new(),
            jobs: BTreeSet::new(),
            next_job: 0,
        }
    }

    /// Bounds the packet bytes held in memory. The newest group of pictures is always kept.
    pub fn with_memory_limit(mut self, bytes: u64) -> Self {
        self.memory_limit = bytes;
        self
    }

    /// Packet bytes in memory now; those already written to disk do not count.
    pub fn resident_bytes(&self) -> u64 {
        let video = self.video.iter().map(|f| f.data.resident());
        let audio = self.audio.iter().map(|p| p.data.resident());
        video.chain(audio).map(|n| n as u64).sum()
    }

    /// The length of video held.
    pub fn span(&self) -> Duration {
        match (self.video.front(), self.video.back()) {
            (Some(first), Some(last)) => last.start + last.duration - first.start,
            _ => Duration::ZERO,
        }
    }

    /// The buffer always begins on a keyframe; frames before the first one are ignored.
    /// Returns the stored frame, or `None` for a frame ignored before the first keyframe.
    pub fn push_video(
        &mut self,
        frame: VideoFrame,
    ) -> Result<Option<Arc<VideoFrame>>, ReplayError> {
        if self
            .video
            .back()
            .is_some_and(|last| frame.start <= last.start)
        {
            return Err(ReplayError::OutOfOrder);
        }
        if self.video.is_empty() && !frame.keyframe {
            return Ok(None);
        }
        let keyframe = frame.keyframe;
        let horizon = (frame.start + frame.duration).saturating_sub(self.retention);
        if keyframe {
            // Before the new group starts, so the last complete group is the one kept.
            self.evict_over_limit();
        }
        let frame = Arc::new(frame);
        self.video.push_back(frame.clone());
        if keyframe {
            self.evict(horizon);
        }
        Ok(Some(frame))
    }

    /// Drops the oldest groups of pictures until the memory limit holds, keeping the newest.
    fn evict_over_limit(&mut self) {
        let excess = self.resident_bytes().saturating_sub(self.memory_limit);
        if excess == 0 {
            return;
        }
        let (mut freed, mut cut) = (0, 0);
        for (index, frame) in self.video.iter().enumerate() {
            if frame.keyframe && index > 0 {
                cut = index;
                if freed >= excess {
                    break;
                }
            }
            freed += frame.data.resident() as u64;
        }
        self.drop_before(cut);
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
        self.drop_before(keep);
    }

    /// Removes the pictures before index `keep` (a keyframe) and the sound and markers that
    /// belonged to them.
    fn drop_before(&mut self, keep: usize) {
        if keep == 0 {
            return;
        }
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
    pub fn push_audio(&mut self, packet: AudioPacket) -> Arc<AudioPacket> {
        let packet = Arc::new(packet);
        self.audio.push_back(packet.clone());
        packet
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
