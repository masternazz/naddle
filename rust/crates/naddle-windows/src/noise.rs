//! "Measure my room": three quiet seconds of the microphone, in memory only, turned into the level
//! the gate should open at.

use crate::CapabilityError;
use crate::audio::{AudioChunk, AudioStream, Notices};
use naddle_core::{AudioSource, ChannelId, VoiceChain, VoiceSettings, gate_for_floor};
use std::sync::Arc;
use std::sync::mpsc::channel;
use std::time::{Duration, Instant};

const LISTEN: Duration = Duration::from_secs(3);

/// The gate level (dB) that suits this microphone and room. `device` is an input endpoint id;
/// `None` is the Windows default. The sound goes through the chain with the gate off (so that
/// suppression and gain count, as they will when recording), is measured, and is dropped.
pub fn measure_noise(device: Option<&str>, voice: &VoiceSettings) -> Result<i8, CapabilityError> {
    let (sink, chunks) = channel::<AudioChunk>();
    let stream = AudioStream::start(
        ChannelId(0),
        "Measure".into(),
        AudioSource::Input(device.map(String::from)),
        sink,
        Arc::new(Notices::default()),
        None,
    )?;
    let mut pcm: Vec<i16> = Vec::new();
    let end = Instant::now() + LISTEN;
    while let Some(wait) = end.checked_duration_since(Instant::now()) {
        if let Ok(chunk) = chunks.recv_timeout(wait) {
            pcm.extend(
                chunk
                    .data
                    .chunks_exact(2)
                    .map(|b| i16::from_le_bytes([b[0], b[1]])),
            );
        }
    }
    drop(stream);
    floor(&pcm, voice)
}

/// The measuring itself, apart from the device.
fn floor(pcm: &[i16], voice: &VoiceSettings) -> Result<i8, CapabilityError> {
    // Under 2 s of sound means the device gave little or nothing.
    if pcm.len() < 2 * 2 * 48_000 {
        return Err(CapabilityError(
            "the microphone gave almost no sound to measure".into(),
        ));
    }
    let mut cleaned = pcm.to_vec();
    let mut chain = VoiceChain::new(&VoiceSettings {
        gate: false,
        ..*voice
    });
    chain.process(&mut cleaned);
    // The chain's first samples are its own silent fill.
    let fill = (chain.delay_samples() * 2).min(cleaned.len());
    Ok(gate_for_floor(&cleaned[fill..]))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hiss(seconds: usize, amplitude: i16) -> Vec<i16> {
        let mut seed = 1u32;
        (0..seconds * 48_000)
            .flat_map(|_| {
                seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                let v = ((seed >> 16) as i16) / (32_767 / amplitude.max(1));
                [v, v]
            })
            .collect()
    }

    #[test]
    fn a_louder_room_gives_a_higher_gate_and_both_are_in_range() {
        let settings = VoiceSettings::default();
        let quiet = floor(&hiss(3, 10), &settings).unwrap();
        let loud = floor(&hiss(3, 1000), &settings).unwrap();
        assert!(loud > quiet, "{loud} vs {quiet}");
        assert!((-80..=-10).contains(&quiet) && (-80..=-10).contains(&loud));
    }

    #[test]
    fn too_little_sound_is_an_error() {
        assert!(floor(&hiss(1, 10), &VoiceSettings::default()).is_err());
    }
}
