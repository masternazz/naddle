//! The open audio streams of a recorder: one per channel that records, opened and closed while the
//! capture loop runs. Opening a device can take hundreds of milliseconds, so it happens on its own
//! thread; the loop only asks (`want`) and collects what finished (`poll`).

use crate::CapabilityError;
use crate::audio::{AudioChunk, AudioStream, Notices, notice_key};
use crate::voice_stage::LiveVoice;
use naddle_core::{AudioSource, ChannelId, PlannedChannel};
use std::sync::Arc;
use std::sync::mpsc::{Receiver, Sender, channel};

type Opened = (usize, Result<AudioStream, CapabilityError>);

struct Slot {
    name: String,
    source: AudioSource,
    /// Marked as the microphone: its sound goes through the voice chain.
    voice: bool,
    /// The newest request. An open that finishes after the request changed follows it.
    wanted: bool,
    /// A thread is opening the stream now.
    opening: bool,
    stream: Option<AudioStream>,
}

pub(crate) struct Streams {
    slots: Vec<Slot>,
    sink: Sender<AudioChunk>,
    notices: Arc<Notices>,
    /// Generated tones instead of devices, for the bench.
    synthetic: bool,
    /// The clean-up settings, which voice channels follow while they run.
    voice: LiveVoice,
    results: Receiver<Opened>,
    report: Sender<Opened>,
}

/// Closing joins the stream's thread, which can wait on Windows for a moment: not on the capture
/// loop.
fn discard(stream: AudioStream) {
    std::thread::spawn(move || drop(stream));
}

impl Streams {
    pub fn new(
        channels: &[PlannedChannel],
        sink: Sender<AudioChunk>,
        notices: Arc<Notices>,
        synthetic: bool,
        voice: LiveVoice,
    ) -> Self {
        let (report, results) = channel();
        Self {
            slots: channels
                .iter()
                .map(|c| Slot {
                    name: c.name.clone(),
                    source: c.source.clone(),
                    voice: c.voice,
                    wanted: false,
                    opening: false,
                    stream: None,
                })
                .collect(),
            sink,
            notices,
            synthetic,
            voice,
            results,
            report,
        }
    }

    /// Asks for channel `index` to be open (`on`) or closed. Never waits.
    pub fn want(&mut self, index: usize, on: bool) {
        let Some(slot) = self.slots.get_mut(index) else {
            return;
        };
        slot.wanted = on;
        if !on {
            self.notices.clear(&notice_key(&slot.name));
            if let Some(stream) = slot.stream.take() {
                discard(stream);
            }
        } else if slot.stream.is_none() && !slot.opening {
            slot.opening = true;
            let (sink, notices, report) =
                (self.sink.clone(), self.notices.clone(), self.report.clone());
            let (name, source, synthetic) =
                (slot.name.clone(), slot.source.clone(), self.synthetic);
            let voice = slot.voice.then(|| self.voice.clone());
            let id = ChannelId(index as u8);
            std::thread::spawn(move || {
                let stream = if synthetic {
                    Ok(AudioStream::synthetic(id, sink, voice))
                } else {
                    AudioStream::start(id, name, source, sink, notices, voice)
                };
                let _ = report.send((index, stream));
            });
        }
    }

    fn accept(&mut self, (index, result): Opened, failed: &mut Vec<String>) {
        let slot = &mut self.slots[index];
        slot.opening = false;
        match result {
            Ok(stream) if slot.wanted && slot.stream.is_none() => slot.stream = Some(stream),
            Ok(stream) => discard(stream),
            Err(error) if slot.wanted => {
                let name = &slot.name;
                self.notices
                    .set(&notice_key(name), format!("{name}: no sound ({error})."));
                failed.push(format!("{name}: {error}"));
            }
            Err(_) => {}
        }
    }

    /// Takes in the streams that finished opening. Returns what failed, in words.
    pub fn poll(&mut self) -> Vec<String> {
        let mut failed = Vec::new();
        while let Ok(done) = self.results.try_recv() {
            self.accept(done, &mut failed);
        }
        failed
    }

    /// Waits for every open in progress, for the start of a recording, before pictures flow.
    pub fn settle(&mut self) -> Vec<String> {
        let mut failed = Vec::new();
        while self.slots.iter().any(|s| s.opening) {
            // `self.report` keeps the channel open, so this waits only for a result.
            if let Ok(done) = self.results.recv() {
                self.accept(done, &mut failed);
            }
        }
        failed
    }

    /// Closes everything and waits, for the end of a recording.
    pub fn clear(&mut self) {
        for slot in &mut self.slots {
            slot.wanted = false;
            slot.stream = None;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    fn planned(count: u8) -> Vec<PlannedChannel> {
        (0..count)
            .map(|n| PlannedChannel {
                id: ChannelId(n),
                name: format!("c{n}"),
                source: AudioSource::Output(None),
                record: true,
                in_mix: true,
                volume_percent: 100,
                delay_ms: 0,
                voice: false,
            })
            .collect()
    }

    fn streams(count: u8) -> (Streams, Receiver<AudioChunk>) {
        let (sink, chunks) = channel();
        let voice = LiveVoice::default();
        let set = Streams::new(
            &planned(count),
            sink,
            Arc::new(Notices::default()),
            true,
            voice,
        );
        (set, chunks)
    }

    fn open(set: &Streams) -> Vec<bool> {
        set.slots.iter().map(|s| s.stream.is_some()).collect()
    }

    #[test]
    fn a_toggle_during_an_open_ends_in_the_newest_state() {
        for (requests, expected) in [
            (vec![true, false], false),
            (vec![true, false, true], true),
            (vec![true, false, true, false], false),
            (vec![false, true], true),
        ] {
            let (mut set, _chunks) = streams(1);
            for on in &requests {
                set.want(0, *on);
            }
            set.settle();
            assert_eq!(open(&set), [expected], "{requests:?}");
        }
    }

    #[test]
    fn asking_never_waits_for_the_device() {
        let (mut set, _chunks) = streams(8);
        let started = std::time::Instant::now();
        (0..8).for_each(|n| set.want(n, true));
        (0..8).for_each(|n| set.want(n, false));
        assert!(started.elapsed() < Duration::from_millis(100));
        set.settle();
        assert_eq!(open(&set), [false; 8]);
    }

    #[test]
    fn an_open_stream_delivers_sound_and_a_closed_one_does_not() {
        let (mut set, chunks) = streams(2);
        set.want(1, true);
        set.settle();
        std::thread::sleep(Duration::from_millis(100));
        let heard: Vec<_> = chunks.try_iter().map(|c| c.channel).collect();
        assert!(!heard.is_empty() && heard.iter().all(|&c| c == ChannelId(1)));
    }
}
