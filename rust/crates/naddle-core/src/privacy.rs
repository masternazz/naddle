//! What may be recorded at each moment, and how capture time maps onto clip time.

use crate::{ChannelId, FocusPrivacy};
use std::collections::BTreeSet;
use std::time::Duration;

pub type ChannelSet = BTreeSet<ChannelId>;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VideoOutput {
    Live,
    Black,
    None,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PrivacyOutput {
    pub video: VideoOutput,
    channels: ChannelSet,
}

impl PrivacyOutput {
    pub fn enabled_channels(&self) -> Vec<ChannelId> {
        self.channels.iter().copied().collect()
    }
}

impl FocusPrivacy {
    /// The output while the recorded game is not in front. Only the `voice` channels (the
    /// microphone) stay when the picture is hidden.
    pub fn apply(self, channels: &ChannelSet, voice: &ChannelSet) -> PrivacyOutput {
        let (video, channels) = match self {
            Self::MaskVideoKeepMic => (
                VideoOutput::Black,
                channels.intersection(voice).copied().collect(),
            ),
            Self::PauseCapture => (VideoOutput::None, ChannelSet::new()),
            Self::Continue => (VideoOutput::Live, channels.clone()),
        };
        PrivacyOutput { video, channels }
    }
}

/// Audio arrives within moments of being captured, so only recent changes can matter.
const REMEMBERED_CHANGES: usize = 64;

/// The history of privacy changes, so late-arriving audio is judged by when it was captured.
pub struct PrivacyTimeline {
    channels: ChannelSet,
    voice: ChannelSet,
    changes: Vec<(Duration, Option<FocusPrivacy>)>,
}

impl PrivacyTimeline {
    pub fn new(channels: ChannelSet, voice: ChannelSet) -> Self {
        Self {
            channels,
            voice,
            changes: Vec::new(),
        }
    }

    /// `None` means live. `at` must not go backwards.
    pub fn change(&mut self, at: Duration, policy: Option<FocusPrivacy>) {
        self.changes.push((at, policy));
        if self.changes.len() > REMEMBERED_CHANGES {
            self.changes.remove(0);
        }
    }

    pub fn remembered(&self) -> usize {
        self.changes.len()
    }

    /// A packet is kept only if no change falls inside it and its moment allows the channel.
    /// Losing one packet is preferable to leaking part of a protected interval.
    pub fn allows(&self, channel: ChannelId, start: Duration, end: Duration) -> bool {
        if self.changes.iter().any(|&(at, _)| at > start && at < end) {
            return false;
        }
        let policy = self
            .changes
            .iter()
            .rev()
            .find(|&&(at, _)| at <= start)
            .and_then(|&(_, policy)| policy);
        match policy {
            None => self.channels.contains(&channel),
            Some(policy) => policy
                .apply(&self.channels, &self.voice)
                .channels
                .contains(&channel),
        }
    }
}

/// A recorder that was not heard from for this long was asleep with the PC, not just busy.
const ASLEEP: Duration = Duration::from_secs(5);

/// Converts capture time to clip time, leaving paused intervals out.
pub struct ReplayClock {
    epoch: Duration,
    pauses: Vec<(Duration, Duration)>,
    paused_at: Option<Duration>,
    /// When `awake` was last called.
    seen: Duration,
}

impl ReplayClock {
    pub fn new(epoch: Duration) -> Self {
        Self {
            epoch,
            pauses: Vec::new(),
            paused_at: None,
            seen: epoch,
        }
    }

    /// Called on every pass of the recorder. The performance counter goes on while the PC sleeps;
    /// that time becomes a finished pause, so it is not in the clip. True when there was one.
    pub fn awake(&mut self, now: Duration) -> bool {
        let before = std::mem::replace(&mut self.seen, now);
        if self.paused_at.is_some() || now.saturating_sub(before) < ASLEEP {
            return false;
        }
        // A pause may have ended after the last pass began.
        let from = self.pauses.last().map_or(before, |p| before.max(p.1));
        self.pauses.push((from, now));
        true
    }

    pub fn pause(&mut self, at: Duration) {
        self.paused_at.get_or_insert(at.max(self.epoch));
    }

    pub fn resume(&mut self, at: Duration) {
        if let Some(started) = self.paused_at.take() {
            self.pauses.push((started, at.max(started)));
        }
    }

    /// `None` for moments before the epoch or inside a pause.
    pub fn map(&self, at: Duration) -> Option<Duration> {
        if self.paused_at.is_some_and(|started| at >= started) {
            return None;
        }
        let mut elapsed = at.checked_sub(self.epoch)?;
        for &(started, ended) in &self.pauses {
            if at < started {
                break;
            }
            if at < ended {
                return None;
            }
            elapsed -= ended - started;
        }
        Some(elapsed)
    }
}
