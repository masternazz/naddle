//! The short sound that confirms a saved clip. The built-in one is two soft notes going up, made
//! here, so it plays even when the Windows sounds are switched off. A person may choose a WAV file
//! of their own instead; it is checked and copied beside the settings as 16-bit PCM.

use std::path::Path;
use std::sync::Mutex;
use windows::Win32::Media::Audio::{PlaySoundW, SND_ASYNC, SND_FLAGS, SND_MEMORY, SND_NODEFAULT};
use windows::core::PCWSTR;

const RATE: u32 = 48_000;
/// Loudest sample of the built-in sound at 100 %: -3 dBFS, so the default 70 % peaks near -6 dBFS.
const FULL: f32 = 0.708 * 32_767.0;
/// The copy of a chosen sound, in the settings folder.
pub const OWN_SAVE_SOUND: &str = "save-sound.wav";
/// A chosen sound may not be bigger or longer than this.
pub const OWN_SOUND_MAX_BYTES: usize = 2 << 20;
const OWN_SOUND_MAX_SECONDS: u32 = 3;

/// A sound as interleaved 16-bit samples.
struct Pcm {
    channels: u16,
    rate: u32,
    samples: Vec<i16>,
}

impl Pcm {
    fn wav(&self, volume_percent: u8) -> Vec<u8> {
        let volume = i32::from(volume_percent.min(100));
        let data: Vec<u8> = self
            .samples
            .iter()
            .flat_map(|&v| ((i32::from(v) * volume / 100) as i16).to_le_bytes())
            .collect();
        let block = self.channels * 2;
        let mut wav = Vec::with_capacity(44 + data.len());
        wav.extend_from_slice(b"RIFF");
        wav.extend_from_slice(&(36 + data.len() as u32).to_le_bytes());
        wav.extend_from_slice(b"WAVEfmt ");
        wav.extend_from_slice(&16u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes()); // PCM
        wav.extend_from_slice(&self.channels.to_le_bytes());
        wav.extend_from_slice(&self.rate.to_le_bytes());
        wav.extend_from_slice(&(self.rate * u32::from(block)).to_le_bytes());
        wav.extend_from_slice(&block.to_le_bytes());
        wav.extend_from_slice(&16u16.to_le_bytes());
        wav.extend_from_slice(b"data");
        wav.extend_from_slice(&(data.len() as u32).to_le_bytes());
        wav.extend_from_slice(&data);
        wav
    }
}

/// The built-in sound, 48 kHz mono, 170 ms: A5 for 70 ms, then E6 (a fifth up) from 55 ms on.
/// Each note is a sine with a little of its octave for warmth, a 4 ms fade in so it does not
/// click, and a quick exponential fade out so it is soft rather than a beep.
fn built_in() -> Pcm {
    let length = RATE as usize * 170 / 1000;
    let note = |hertz: f32, start: f32, end: f32, t: f32| -> f32 {
        if t < start || t >= end {
            return 0.0;
        }
        let age = t - start;
        let rise = (age / 0.004).min(1.0);
        // Down by about 40 dB at the end of the note, and exactly silent there.
        let fall = (-age / ((end - start) / 4.6)).exp() * (1.0 - age / (end - start));
        let phase = std::f32::consts::TAU * hertz * age;
        (phase.sin() + 0.15 * (2.0 * phase).sin()) * rise * fall
    };
    let raw: Vec<f32> = (0..length)
        .map(|n| {
            let t = n as f32 / RATE as f32;
            note(880.0, 0.0, 0.070, t) + note(1_318.5, 0.055, 0.170, t)
        })
        .collect();
    let peak = raw.iter().fold(0.0f32, |top, v| top.max(v.abs()));
    Pcm {
        channels: 1,
        rate: RATE,
        samples: raw
            .iter()
            .map(|v| (v * FULL / peak).round() as i16)
            .collect(),
    }
}

/// The built-in sound as a WAV file.
pub fn save_sound_wav(volume_percent: u8) -> Vec<u8> {
    built_in().wav(volume_percent)
}

fn u16_at(bytes: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([bytes[at], bytes[at + 1]])
}

fn u32_at(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]])
}

/// Reads a WAV file of 8, 16, 24 or 32-bit whole numbers or 32-bit floats, in mono or stereo, no
/// bigger and no longer than a chosen sound may be. The message says what is wrong in plain words.
fn read_wav(bytes: &[u8]) -> Result<Pcm, String> {
    const UNSUPPORTED: &str = "Naddle can play WAV files with 8, 16, 24 or 32-bit sound, in mono \
        or stereo. Save the sound again in one of those.";
    if bytes.len() > OWN_SOUND_MAX_BYTES {
        return Err("The file is larger than 2 MB. Choose a shorter sound.".into());
    }
    if bytes.len() < 12 || &bytes[..4] != b"RIFF" || &bytes[8..12] != b"WAVE" {
        return Err("This is not a WAV file.".into());
    }
    let (mut format, mut data) = (None, None);
    let mut at = 12;
    while at + 8 <= bytes.len() {
        let size = u32_at(bytes, at + 4) as usize;
        let body = &bytes[at + 8..(at + 8).saturating_add(size).min(bytes.len())];
        match &bytes[at..at + 4] {
            b"fmt " if body.len() >= 16 => format = Some(body),
            b"data" => data = Some(body),
            _ => {}
        }
        // Chunks start on even bytes.
        at = at.saturating_add(8 + size + size % 2);
    }
    let (Some(format), Some(data)) = (format, data) else {
        return Err("This WAV file is damaged or has no sound in it.".into());
    };
    let mut tag = u16_at(format, 0);
    // WAVE_FORMAT_EXTENSIBLE keeps the real format at the start of its sub-format.
    if tag == 0xFFFE && format.len() >= 26 {
        tag = u16_at(format, 24);
    }
    let (channels, rate, bits) = (u16_at(format, 2), u32_at(format, 4), u16_at(format, 14));
    if !(1..=2).contains(&channels) || !(8_000..=192_000).contains(&rate) {
        return Err(UNSUPPORTED.into());
    }
    let width = usize::from(bits / 8);
    let convert: fn(&[u8]) -> i16 = match (tag, bits) {
        (1, 8) => |b| (i16::from(b[0]) - 128) << 8,
        (1, 16) => |b| i16::from_le_bytes([b[0], b[1]]),
        (1, 24) => |b| i16::from_le_bytes([b[1], b[2]]),
        (1, 32) => |b| i16::from_le_bytes([b[2], b[3]]),
        (3, 32) => |b| {
            (f32::from_le_bytes([b[0], b[1], b[2], b[3]]) * 32_767.0).clamp(-32_768.0, 32_767.0)
                as i16
        },
        _ => return Err(UNSUPPORTED.into()),
    };
    let frame = width * usize::from(channels);
    let frames = data.len() / frame;
    if frames == 0 {
        return Err("This WAV file has no sound in it.".into());
    }
    if frames > (OWN_SOUND_MAX_SECONDS * rate) as usize {
        return Err("The sound is longer than 3 seconds. Choose a shorter one.".into());
    }
    Ok(Pcm {
        channels,
        rate,
        samples: data[..frames * frame]
            .chunks_exact(width)
            .map(convert)
            .collect(),
    })
}

/// Checks a chosen sound and gives the file to keep: the same sound as 16-bit PCM, which Windows
/// plays everywhere and the volume can scale.
pub fn own_save_sound(bytes: &[u8]) -> Result<Vec<u8>, String> {
    read_wav(bytes).map(|pcm| pcm.wav(100))
}

/// The sound now playing. Windows reads an asynchronous sound from memory while it plays, so it
/// is only replaced after that sound is stopped.
static PLAYING: Mutex<Vec<u8>> = Mutex::new(Vec::new());

/// Plays the chosen sound, or the built-in one when `own` is `None` or cannot be read, without
/// waiting. A sound that is already playing stops.
pub fn play_save_sound(volume_percent: u8, own: Option<&Path>) {
    let chosen = own
        .and_then(|path| std::fs::read(path).ok())
        .and_then(|bytes| read_wav(&bytes).ok());
    let wav = chosen.unwrap_or_else(built_in).wav(volume_percent);
    let mut playing = PLAYING.lock().unwrap_or_else(|p| p.into_inner());
    // SAFETY: a null sound stops whatever this process plays, so the old buffer is no longer read
    // when it is replaced. The new one stays in `PLAYING` until the next call stops it in turn.
    unsafe {
        let _ = PlaySoundW(PCWSTR::null(), None, SND_FLAGS(0));
        *playing = wav;
        let _ = PlaySoundW(
            PCWSTR(playing.as_ptr().cast()),
            None,
            SND_MEMORY | SND_ASYNC | SND_NODEFAULT,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn samples(wav: &[u8]) -> Vec<i16> {
        read_wav(wav).unwrap().samples
    }

    fn peak(pcm: &[i16]) -> u16 {
        pcm.iter().map(|v| v.unsigned_abs()).max().unwrap()
    }

    #[test]
    fn the_built_in_sound_is_short_soft_and_scaled_by_its_volume() {
        let wav = save_sound_wav(70);
        let pcm = samples(&wav);
        let ms = pcm.len() * 1000 / RATE as usize;
        assert!((120..=200).contains(&ms), "{ms} ms");
        let dbfs = 20.0 * (f32::from(peak(&pcm)) / 32_768.0).log10();
        assert!((-6.5..=-5.5).contains(&dbfs), "{dbfs} dBFS");
        // It starts and ends in silence, so it does not click.
        assert!(pcm[0].unsigned_abs() < 100 && pcm[pcm.len() - 1].unsigned_abs() < 100);
        assert!(peak(&samples(&save_sound_wav(35))).abs_diff(peak(&pcm) / 2) <= 1);
        assert!(samples(&save_sound_wav(0)).iter().all(|&v| v == 0));
    }

    /// A WAV file with any format tag, sample size and sample bytes.
    fn file(tag: u16, channels: u16, rate: u32, bits: u16, data: &[u8]) -> Vec<u8> {
        let mut wav = b"RIFF\0\0\0\0WAVEfmt \x10\0\0\0".to_vec();
        for part in [&tag.to_le_bytes()[..], &channels.to_le_bytes()] {
            wav.extend_from_slice(part);
        }
        wav.extend_from_slice(&rate.to_le_bytes());
        wav.extend_from_slice(&(rate * u32::from(channels * bits / 8)).to_le_bytes());
        wav.extend_from_slice(&(channels * bits / 8).to_le_bytes());
        wav.extend_from_slice(&bits.to_le_bytes());
        // A chunk the reader must step over, with its odd size padded.
        wav.extend_from_slice(b"LIST\x03\0\0\0abc\0");
        wav.extend_from_slice(b"data");
        wav.extend_from_slice(&(data.len() as u32).to_le_bytes());
        wav.extend_from_slice(data);
        wav
    }

    #[test]
    fn a_chosen_sound_is_read_from_the_usual_formats_and_kept_as_16_bit() {
        let half = 0.5f32.to_le_bytes();
        for (tag, bits, sample) in [
            (1, 8, &[192u8][..]),
            (1, 16, &0x4000i16.to_le_bytes()[..]),
            (1, 24, &[0, 0, 0x40]),
            (1, 32, &[0, 0, 0, 0x40]),
            (3, 32, &half),
        ] {
            let kept = own_save_sound(&file(tag, 1, 44_100, bits, sample)).unwrap();
            let pcm = read_wav(&kept).unwrap();
            assert_eq!((pcm.channels, pcm.rate), (1, 44_100));
            assert!(pcm.samples[0].abs_diff(0x4000) <= 1, "{tag} {bits}");
            // The volume scales it before it plays.
            assert!(read_wav(&pcm.wav(50)).unwrap().samples[0].abs_diff(0x2000) <= 1);
        }
    }

    #[test]
    fn anything_else_is_refused_in_plain_words() {
        let second = vec![0u8; 48_000 * 4];
        assert!(own_save_sound(&file(1, 2, 48_000, 16, &second)).is_ok());
        let long = own_save_sound(&file(1, 2, 48_000, 16, &[second.as_slice(); 4].concat()));
        assert!(long.unwrap_err().contains("longer than 3 seconds"));
        let big = vec![0u8; OWN_SOUND_MAX_BYTES + 1];
        assert!(
            own_save_sound(&big)
                .unwrap_err()
                .contains("larger than 2 MB")
        );
        assert!(
            own_save_sound(b"ID3 an mp3 file")
                .unwrap_err()
                .contains("not a WAV")
        );
        let six = own_save_sound(&file(1, 6, 48_000, 16, &[0; 12]));
        assert!(six.unwrap_err().contains("mono or stereo"));
        let empty = own_save_sound(&file(1, 1, 48_000, 16, &[]));
        assert!(empty.unwrap_err().contains("no sound"));
        let mut cut = file(1, 1, 48_000, 16, &[0; 8]);
        cut.truncate(30);
        assert!(own_save_sound(&cut).is_err());
    }
}
