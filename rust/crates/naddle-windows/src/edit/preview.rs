//! A file the page can play to hear one track as the new clip would have it.

use super::sound::{RATE, Stage};
use super::{Source, cancelled};
use crate::CapabilityError;
use crate::media_foundation::MediaFoundation;
use naddle_core::level_of_peak;
use std::fs::File;
use std::io::{BufWriter, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TrackPreview {
    pub file: PathBuf,
    /// 20 a second, 0 to 100.
    pub peaks: Vec<u8>,
}

/// Frames per peak.
const PEAK_FRAMES: usize = RATE as usize / 20;
/// Frames decoded at a time, so a two hour clip never sits in memory.
const BLOCK: usize = RATE as usize;
static COUNTER: AtomicU64 = AtomicU64::new(0);

/// Decodes channel `track` (not counting the mix) into a WAV file in `folder`, with its peaks
/// found in the same pass. WAV because WebView2 plays and seeks it to the sample, unlike AAC
/// without an edit list. Stops with an error when `cancel` is set; no file is left then.
pub fn track_preview(
    clip: &Path,
    track: usize,
    clean_voice: bool,
    folder: &Path,
    cancel: &AtomicBool,
) -> Result<TrackPreview, CapabilityError> {
    let _started = MediaFoundation::start()?;
    let source = Source::open(clip)?;
    let stream = *source
        .sound
        .get(track + usize::from(source.has_mix))
        .filter(|_| track < source.tracks.len())
        .ok_or_else(|| CapabilityError("the clip has no such track".into()))?;
    std::fs::create_dir_all(folder)?;
    let file = folder.join(format!(
        "preview-{}.wav",
        COUNTER.fetch_add(1, Ordering::Relaxed)
    ));
    let result = write(&source, stream, clean_voice, &file, cancel);
    match result {
        Ok(peaks) => Ok(TrackPreview { file, peaks }),
        Err(error) => {
            let _ = std::fs::remove_file(&file);
            Err(error)
        }
    }
}

fn write(
    source: &Source,
    stream: usize,
    clean_voice: bool,
    file: &Path,
    cancel: &AtomicBool,
) -> Result<Vec<u8>, CapabilityError> {
    source.select(&[stream], false)?;
    source.seek(0)?;
    let mut stage = Stage::new(stream, clean_voice);
    stage.begin(source, 0)?;
    let mut out = BufWriter::new(File::create(file)?);
    out.write_all(&header(0))?;
    let (mut at, mut peaks) = (0i64, Vec::new());
    loop {
        cancelled(cancel)?;
        let (pcm, real) = stage.block(source, at, BLOCK)?;
        let pcm = &pcm[..real * 2];
        for part in pcm.chunks(PEAK_FRAMES * 2) {
            let top = part.iter().map(|s| s.unsigned_abs()).max().unwrap_or(0);
            peaks.push(level_of_peak(top));
        }
        out.write_all(
            &pcm.iter()
                .flat_map(|s| s.to_le_bytes())
                .collect::<Vec<u8>>(),
        )?;
        at += real as i64;
        if real < BLOCK {
            break;
        }
    }
    if at == 0 {
        return Err(CapabilityError("that track holds no sound".into()));
    }
    out.seek(SeekFrom::Start(0))?;
    out.write_all(&header(at as u32 * 4))?;
    out.flush()?;
    Ok(peaks)
}

/// A 16-bit stereo 48 kHz PCM header for `data` bytes of sound.
fn header(data: u32) -> [u8; 44] {
    let mut h = [0u8; 44];
    let fields: [(&[u8], usize); 12] = [
        (b"RIFF", 0),
        (&(36 + data).to_le_bytes(), 4),
        (b"WAVEfmt ", 8),
        (&16u32.to_le_bytes(), 16),
        (&1u16.to_le_bytes(), 20),
        (&2u16.to_le_bytes(), 22),
        (&(RATE as u32).to_le_bytes(), 24),
        (&(RATE as u32 * 4).to_le_bytes(), 28),
        (&4u16.to_le_bytes(), 32),
        (&16u16.to_le_bytes(), 34),
        (b"data", 36),
        (&data.to_le_bytes(), 40),
    ];
    for (bytes, at) in fields {
        h[at..at + bytes.len()].copy_from_slice(bytes);
    }
    h
}
