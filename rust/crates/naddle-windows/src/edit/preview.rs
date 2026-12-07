//! A file the page can play to hear one track as the new clip would have it.

use super::sound::{RATE, Stage};
use super::{Source, cancelled};
use crate::CapabilityError;
use crate::media_foundation::MediaFoundation;
use naddle_core::{TrackEdit, check_preview, level_of_peak};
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
/// without an edit list. Stops with an error when `cancel` is set; no file is left then. It is not
/// made when it would leave less than `reserve_bytes` of the disk free. Of `edit` the clean-up,
/// mono and balance are applied; the page sets the volume itself.
pub fn track_preview(
    clip: &Path,
    track: usize,
    edit: &TrackEdit,
    folder: &Path,
    reserve_bytes: u64,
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
    // What is already written counts as free, since it is part of the size asked about.
    let check = |frames: i64, written: i64| {
        let free = crate::free_bytes(folder).map(|free| free + written as u64 * 4);
        check_preview(frames as f64 / RATE as f64, free, reserve_bytes).map_err(CapabilityError)
    };
    check((source.duration().unwrap_or(0.0) * RATE as f64) as i64, 0)?;
    let file = folder.join(format!(
        "preview-{}.wav",
        COUNTER.fetch_add(1, Ordering::Relaxed)
    ));
    let result = write(&source, stream, edit, &file, &check, cancel);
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
    edit: &TrackEdit,
    file: &Path,
    check: &dyn Fn(i64, i64) -> Result<(), CapabilityError>,
    cancel: &AtomicBool,
) -> Result<Vec<u8>, CapabilityError> {
    source.select(&[stream], false)?;
    source.seek(0)?;
    let mut stage = Stage::new(stream, edit);
    stage.begin(source, 0)?;
    let mut out = BufWriter::new(File::create(file)?);
    out.write_all(&header(0))?;
    let (mut at, mut peaks) = (0i64, Vec::new());
    loop {
        cancelled(cancel)?;
        let (pcm, real) = stage.block(source, at, BLOCK)?;
        // Again, for a clip that does not say how long it is or a disk that fills meanwhile.
        check(at + real as i64, at)?;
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
