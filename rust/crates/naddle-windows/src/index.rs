//! Makes a finished recording an ordinary MP4. A recording is written in fragments, so that a
//! crash costs only its last second. But Windows can stop reading such a file for good where the
//! header of a fragment lies across a multiple of 256 KiB and the sound before it ended a packet or
//! more earlier than the picture, as happens where a slow PC leaves out pictures. Other players read
//! on. So the finished file gets one index for everything, as a saved clip has, and the fragment
//! headers become part of the media data, where nobody looks.

use std::fs::OpenOptions;
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::Path;

/// Far more than any header needs; a larger one is not from this program.
const LARGEST_HEADER: u64 = 64 << 20;

/// What the fragments say about one track.
#[derive(Default)]
struct Samples {
    track: u32,
    /// Samples in a row with the same duration: how many, and the duration.
    durations: Vec<(u32, u32)>,
    sizes: Vec<u32>,
    /// Numbers of the samples that stand alone, from 1.
    keyframes: Vec<u32>,
    /// Where each run of samples lies, and how many it has.
    chunks: Vec<(u64, u32)>,
}

fn unknown() -> io::Error {
    io::Error::other("not a recording this can index")
}

fn number(data: &[u8], at: usize) -> io::Result<u32> {
    let bytes = data.get(at..at + 4).ok_or_else(unknown)?;
    Ok(u32::from_be_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
}

fn long_number(data: &[u8], at: usize) -> io::Result<u64> {
    Ok(u64::from(number(data, at)?) << 32 | u64::from(number(data, at + 4)?))
}

/// The boxes inside `data`: their kinds and contents.
fn boxes(mut data: &[u8]) -> io::Result<Vec<([u8; 4], &[u8])>> {
    let mut found = Vec::new();
    while !data.is_empty() {
        let size = number(data, 0)? as usize;
        if size < 8 || size > data.len() {
            return Err(unknown());
        }
        found.push(([data[4], data[5], data[6], data[7]], &data[8..size]));
        data = &data[size..];
    }
    Ok(found)
}

fn find<'a>(data: &'a [u8], path: &[&[u8; 4]]) -> io::Result<&'a [u8]> {
    path.iter().try_fold(data, |data, kind| {
        let inside = boxes(data)?;
        let found = inside.into_iter().find(|(k, _)| k == *kind);
        found.map(|(_, content)| content).ok_or_else(unknown)
    })
}

/// Adds the samples a fragment header lists. Windows states everything for every sample; a header
/// that leaves something to defaults is not from it.
fn add_fragment(header: &[u8], all: &mut Vec<Samples>) -> io::Result<()> {
    for (_, traf) in boxes(header)?.iter().filter(|(kind, _)| kind == b"traf") {
        let about = find(traf, &[b"tfhd"])?;
        let track = number(about, 4)?;
        if number(about, 0)? & 1 == 0 {
            return Err(unknown());
        }
        let base = long_number(about, 8)?;
        let index = all.iter().position(|s| s.track == track);
        let index = index.unwrap_or_else(|| {
            all.push(Samples {
                track,
                ..Default::default()
            });
            all.len() - 1
        });
        let samples = &mut all[index];
        for (_, run) in boxes(traf)?.iter().filter(|(kind, _)| kind == b"trun") {
            let (has, count) = (number(run, 0)? & 0xFF_FFFF, number(run, 4)?);
            // Position, duration, size and flags, and perhaps a shift of the time shown.
            if has & !0x800 != 0x701 {
                return Err(unknown());
            }
            let width = if has & 0x800 == 0 { 12 } else { 16 };
            let from = base.checked_add_signed(i64::from(number(run, 8)? as i32));
            samples.chunks.push((from.ok_or_else(unknown)?, count));
            for at in (0..count as usize).map(|n| 12 + n * width) {
                let (duration, size) = (number(run, at)?, number(run, at + 4)?);
                if width == 16 && number(run, at + 12)? != 0 {
                    return Err(unknown());
                }
                match samples.durations.last_mut() {
                    Some((n, same)) if *same == duration => *n += 1,
                    _ => samples.durations.push((1, duration)),
                }
                samples.sizes.push(size);
                if number(run, at + 8)? & 0x1_0000 == 0 {
                    samples.keyframes.push(samples.sizes.len() as u32);
                }
            }
        }
    }
    Ok(())
}

fn put(out: &mut Vec<u8>, kind: &[u8; 4], content: &[u8]) -> io::Result<()> {
    let size = u32::try_from(content.len() + 8).map_err(|_| unknown())?;
    out.extend(size.to_be_bytes());
    out.extend(kind);
    out.extend(content);
    Ok(())
}

/// A table: version and flags, then `before`, the number of rows, and the rows.
fn put_table(
    out: &mut Vec<u8>,
    kind: &[u8; 4],
    before: &[u8],
    rows: usize,
    content: impl Iterator<Item = u32>,
) -> io::Result<()> {
    let mut table = vec![0; 4];
    table.extend(before);
    table.extend((rows as u32).to_be_bytes());
    table.extend(content.flat_map(u32::to_be_bytes));
    put(out, kind, &table)
}

/// `header` (of a movie, track or medium) with another duration, which is at `short` in the old
/// version of the box and at `long` in the new one.
fn with_duration(header: &[u8], short: usize, long: usize, duration: u64) -> io::Result<Vec<u8>> {
    let mut header = header.to_vec();
    let (at, bytes) = if header.first() == Some(&1) {
        (long, duration.to_be_bytes().to_vec())
    } else {
        let duration = u32::try_from(duration).map_err(|_| unknown())?;
        (short, duration.to_be_bytes().to_vec())
    };
    let place = header.get_mut(at..at + bytes.len()).ok_or_else(unknown)?;
    place.copy_from_slice(&bytes);
    Ok(header)
}

fn sample_tables(old: &[u8], samples: &Samples) -> io::Result<Vec<u8>> {
    let mut out = Vec::new();
    put(&mut out, b"stsd", find(old, &[b"stsd"])?)?;
    let durations = &samples.durations;
    let rows = durations.iter().flat_map(|&(n, duration)| [n, duration]);
    put_table(&mut out, b"stts", &[], durations.len(), rows)?;
    let keyframes = &samples.keyframes;
    // Without this table every sample stands alone, as with sound.
    if keyframes.len() < samples.sizes.len() {
        let rows = keyframes.iter().copied();
        put_table(&mut out, b"stss", &[], keyframes.len(), rows)?;
    }
    // Only where the number of samples in a chunk changes.
    let mut counts: Vec<[u32; 3]> = Vec::new();
    for (number, &(_, count)) in (1..).zip(&samples.chunks) {
        if counts.last().is_none_or(|last| last[1] != count) {
            counts.push([number, count, 1]);
        }
    }
    let rows = counts.iter().flatten().copied();
    put_table(&mut out, b"stsc", &[], counts.len(), rows)?;
    let sizes = &samples.sizes;
    put_table(
        &mut out,
        b"stsz",
        &[0; 4],
        sizes.len(),
        sizes.iter().copied(),
    )?;
    let chunks = &samples.chunks;
    let rows = chunks
        .iter()
        .flat_map(|&(at, _)| [(at >> 32) as u32, at as u32]);
    put_table(&mut out, b"co64", &[], chunks.len(), rows)?;
    Ok(out)
}

/// The index for all of `samples`, made from the one a fragmented file begins with.
fn index(old: &[u8], all: &[Samples]) -> io::Result<Vec<u8>> {
    /// Copies `old`, the content of one box, and puts in what `samples` of one track add.
    /// `length` is that of the medium, and `shown` the same in the movie's own units.
    fn track(old: &[u8], samples: &Samples, length: u64, shown: u64) -> io::Result<Vec<u8>> {
        let mut out = Vec::new();
        for (kind, content) in boxes(old)? {
            let new = match &kind {
                b"mdia" | b"minf" => track(content, samples, length, shown)?,
                b"tkhd" => with_duration(content, 20, 28, shown)?,
                b"mdhd" => with_duration(content, 16, 24, length)?,
                b"stbl" => sample_tables(content, samples)?,
                _ => content.to_vec(),
            };
            put(&mut out, &kind, &new)?;
        }
        Ok(out)
    }
    let scale = |header: &[u8]| number(header, if header.first() == Some(&1) { 20 } else { 12 });
    let movie = find(old, &[b"mvhd"])?;
    let movie_scale = scale(movie)?;
    let (mut tracks, mut longest) = (Vec::new(), 0);
    for (_, content) in boxes(old)?.iter().filter(|(kind, _)| kind == b"trak") {
        let about = find(content, &[b"tkhd"])?;
        let id = number(about, if about.first() == Some(&1) { 20 } else { 12 })?;
        let none = Samples::default();
        let samples = all.iter().find(|s| s.track == id).unwrap_or(&none);
        let units = samples.durations.iter();
        let length: u64 = units.map(|&(n, each)| u64::from(n) * u64::from(each)).sum();
        let own_scale = scale(find(content, &[b"mdia", b"mdhd"])?)?.max(1);
        let shown = length.saturating_mul(movie_scale.into()) / u64::from(own_scale);
        longest = longest.max(shown);
        tracks.push(track(content, samples, length, shown)?);
    }
    let mut tracks = tracks.into_iter();
    let mut content = Vec::new();
    for (kind, old) in boxes(old)? {
        match &kind {
            b"mvhd" => put(&mut content, &kind, &with_duration(old, 16, 24, longest)?)?,
            b"trak" => put(&mut content, &kind, &tracks.next().unwrap_or_default())?,
            // Says that fragments follow.
            b"mvex" => {}
            _ => put(&mut content, &kind, old)?,
        }
    }
    let mut out = Vec::new();
    put(&mut out, b"moov", &content)?;
    Ok(out)
}

/// Indexes the recording at `path`, which nobody may be writing any more. A torn last fragment is
/// left out, and a file without fragments is left alone. The file stays as it was if this fails,
/// and it can be played at every moment in between.
pub fn index_recording(path: &Path) -> io::Result<()> {
    let mut file = OpenOptions::new().read(true).write(true).open(path)?;
    let length = file.metadata()?.len();
    let (mut first, mut fragment, mut all) = (None, None, Vec::new());
    let mut at = 0;
    while at + 16 <= length {
        let mut header = [0; 16];
        file.seek(SeekFrom::Start(at))?;
        file.read_exact(&mut header)?;
        let (start, size) = match number(&header, 0)? {
            1 => (16, long_number(&header, 8)?),
            size => (8, u64::from(size)),
        };
        if size < start || size > length - at {
            break;
        }
        let mut content = || {
            if size > LARGEST_HEADER {
                return Err(unknown());
            }
            let mut content = vec![0; (size - start) as usize];
            file.seek(SeekFrom::Start(at + start))?;
            file.read_exact(&mut content)?;
            Ok(content)
        };
        match &header[4..8] {
            b"moov" if first.is_none() => first = Some((at, content()?)),
            b"moof" => fragment = Some(content()?),
            // Only now is all of the fragment known to be there.
            b"mdat" => {
                if let Some(fragment) = fragment.take() {
                    add_fragment(&fragment, &mut all)?;
                }
            }
            _ => {}
        }
        at += size;
    }
    let Some((old_at, old)) = first.filter(|_| !all.is_empty()) else {
        return Ok(());
    };
    let new = index(&old, &all)?;
    file.seek(SeekFrom::Start(length))?;
    if let Err(error) = file.write_all(&new).and_then(|()| file.sync_data()) {
        let _ = file.set_len(length);
        return Err(error);
    }
    // One write turns everything from the old index to the new one into media data.
    let mut data = [0; 16];
    data[3] = 1;
    data[4..8].copy_from_slice(b"mdat");
    data[8..].copy_from_slice(&(length - old_at).to_be_bytes());
    file.seek(SeekFrom::Start(old_at))?;
    file.write_all(&data)?;
    file.sync_data()
}
