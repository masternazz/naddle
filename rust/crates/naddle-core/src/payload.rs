//! Encoded packet bytes, held in memory or, for long replays, in files on disk.
//!
//! A [`DiskStore`] gathers consecutive packets into chunks of about 16 MB. A full chunk is handed to
//! a writer thread, which writes it to a delete-on-close file and frees its memory. The thread that
//! encodes never waits for the disk: if the disk fails or lags, packets simply stay in memory.

use std::borrow::Cow;
use std::fs::{File, OpenOptions};
use std::io::{self, Write};
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::sync::mpsc::{self, Receiver, Sender};
use std::sync::{Arc, Mutex, MutexGuard};

const CHUNK_BYTES: usize = 16 << 20;
/// Chunks waiting for the writer, beyond which the disk counts as too slow.
const MAX_WAITING: usize = 4;
const PREFIX: &str = "naddle-replay-";
const SUFFIX: &str = ".bin";

fn locked<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|p| p.into_inner())
}

enum State {
    Memory(Arc<Vec<u8>>),
    File(File),
}

/// Consecutive packets, in memory until written and then only in a file. Dropping the last
/// reference deletes the file, so whatever holds a `Payload` keeps its bytes alive.
pub struct Chunk {
    state: Mutex<State>,
    in_memory: AtomicBool,
}

impl Chunk {
    fn read(&self, start: usize, len: usize) -> io::Result<Vec<u8>> {
        match &*locked(&self.state) {
            State::Memory(bytes) => Ok(bytes[start..start + len].to_vec()),
            State::File(file) => {
                let mut buffer = vec![0; len];
                read_at(file, &mut buffer, start as u64)?;
                Ok(buffer)
            }
        }
    }

    /// Writes the bytes to a new file and frees them. On failure they stay in memory.
    fn spill(&self, path: &Path) -> io::Result<()> {
        let bytes = match &*locked(&self.state) {
            State::Memory(bytes) => bytes.clone(),
            State::File(_) => return Ok(()),
        };
        let mut file = create(path)?;
        file.write_all(&bytes)?;
        *locked(&self.state) = State::File(file);
        self.in_memory.store(false, Ordering::SeqCst);
        Ok(())
    }
}

#[cfg(windows)]
fn create(path: &Path) -> io::Result<File> {
    use std::os::windows::fs::OpenOptionsExt;
    const DELETE: u32 = 0x0001_0000;
    const GENERIC_READ: u32 = 0x8000_0000;
    const GENERIC_WRITE: u32 = 0x4000_0000;
    const SHARE_READ_WRITE: u32 = 3;
    const FILE_FLAG_DELETE_ON_CLOSE: u32 = 0x0400_0000;
    OpenOptions::new()
        .create_new(true)
        .read(true)
        .write(true)
        .access_mode(GENERIC_READ | GENERIC_WRITE | DELETE)
        // Without sharing delete, nobody else can remove the file while it is open, which is how
        // clean-up tells a file in use from a leftover.
        .share_mode(SHARE_READ_WRITE)
        .custom_flags(FILE_FLAG_DELETE_ON_CLOSE)
        .open(path)
}

#[cfg(not(windows))]
fn create(path: &Path) -> io::Result<File> {
    let file = OpenOptions::new()
        .create_new(true)
        .read(true)
        .write(true)
        .open(path)?;
    std::fs::remove_file(path)?;
    Ok(file)
}

#[cfg(windows)]
fn read_at(file: &File, mut buffer: &mut [u8], mut at: u64) -> io::Result<()> {
    use std::os::windows::fs::FileExt;
    while !buffer.is_empty() {
        let read = file.seek_read(buffer, at)?;
        if read == 0 {
            return Err(io::ErrorKind::UnexpectedEof.into());
        }
        buffer = &mut buffer[read..];
        at += read as u64;
    }
    Ok(())
}

#[cfg(not(windows))]
fn read_at(file: &File, buffer: &mut [u8], at: u64) -> io::Result<()> {
    std::os::unix::fs::FileExt::read_exact_at(file, buffer, at)
}

/// The bytes of one packet.
#[derive(Clone)]
pub enum Payload {
    Own(Vec<u8>),
    Shared {
        chunk: Arc<Chunk>,
        start: usize,
        len: usize,
    },
}

impl std::fmt::Debug for Payload {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "Payload({} bytes)", self.len())
    }
}

impl From<Vec<u8>> for Payload {
    fn from(bytes: Vec<u8>) -> Self {
        Self::Own(bytes)
    }
}

impl Payload {
    pub fn len(&self) -> usize {
        match self {
            Self::Own(bytes) => bytes.len(),
            Self::Shared { len, .. } => *len,
        }
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// The bytes. Reading a file can fail; the caller says so rather than writing a bad clip.
    pub fn read(&self) -> io::Result<Cow<'_, [u8]>> {
        match self {
            Self::Own(bytes) => Ok(Cow::Borrowed(bytes)),
            Self::Shared { chunk, start, len } => chunk.read(*start, *len).map(Cow::Owned),
        }
    }

    /// Bytes this packet holds in memory right now.
    pub fn resident(&self) -> usize {
        match self {
            Self::Own(bytes) => bytes.len(),
            Self::Shared { chunk, len, .. } if chunk.in_memory.load(Ordering::SeqCst) => *len,
            Self::Shared { .. } => 0,
        }
    }
}

/// Turns packets into [`Payload`]s backed by files in one folder.
pub struct DiskStore {
    chunk_bytes: usize,
    filling: Option<(Arc<Chunk>, usize)>,
    writer: Option<Sender<Arc<Chunk>>>,
    waiting: Arc<AtomicUsize>,
    failure: Arc<Mutex<Option<String>>>,
}

fn fail(failure: &Mutex<Option<String>>, why: String) {
    locked(failure).get_or_insert(why);
}

impl DiskStore {
    /// Removes leftovers of earlier runs (after a power cut) that nothing has open, and starts the
    /// writer. A folder that cannot be made is a failed store from the start.
    pub fn open(folder: &Path) -> Self {
        Self::open_with(folder, CHUNK_BYTES)
    }

    /// As `open`, with chunks of `chunk_bytes`, so that small data reaches the disk too.
    pub fn open_with(folder: &Path, chunk_bytes: usize) -> Self {
        let failure = Arc::new(Mutex::new(None));
        let waiting = Arc::new(AtomicUsize::new(0));
        let mut store = Self {
            chunk_bytes,
            filling: None,
            writer: None,
            waiting: waiting.clone(),
            failure: failure.clone(),
        };
        if let Err(error) = std::fs::create_dir_all(folder) {
            fail(
                &failure,
                format!("the replay folder cannot be made: {error}"),
            );
            return store;
        }
        for entry in std::fs::read_dir(folder).into_iter().flatten().flatten() {
            let name = entry.file_name();
            let name = name.to_string_lossy();
            if name.starts_with(PREFIX) && name.ends_with(SUFFIX) {
                // Fails while the file is open elsewhere, which is the right outcome.
                let _ = std::fs::remove_file(entry.path());
            }
        }
        let (sender, inbox) = mpsc::channel();
        let folder = folder.to_path_buf();
        std::thread::spawn(move || write_chunks(&folder, &inbox, &waiting, &failure));
        store.writer = Some(sender);
        store
    }

    /// Why the store gave up on the disk, if it did. Later packets stay in memory.
    pub fn failure(&self) -> Option<String> {
        locked(&self.failure).clone()
    }

    /// Moves an owned payload into the current chunk. Never waits for the disk.
    pub fn place(&mut self, payload: Payload) -> Payload {
        let Payload::Own(bytes) = payload else {
            return payload;
        };
        if self.failure().is_some() {
            return Payload::Own(bytes);
        }
        let (chunk, used) = self.filling.get_or_insert_with(|| {
            // Sized at once: growing would copy megabytes on the encoding thread.
            let room = self.chunk_bytes + self.chunk_bytes / 8;
            let state = State::Memory(Arc::new(Vec::with_capacity(room)));
            let chunk = Chunk {
                state: Mutex::new(state),
                in_memory: AtomicBool::new(true),
            };
            (Arc::new(chunk), 0)
        });
        let start = *used;
        if let State::Memory(all) = &mut *locked(&chunk.state) {
            Arc::make_mut(all).extend_from_slice(&bytes);
        }
        *used += bytes.len();
        let payload = Payload::Shared {
            chunk: chunk.clone(),
            start,
            len: bytes.len(),
        };
        if *used >= self.chunk_bytes {
            self.seal();
        }
        payload
    }

    fn seal(&mut self) {
        let Some((chunk, _)) = self.filling.take() else {
            return;
        };
        if self.waiting.load(Ordering::SeqCst) >= MAX_WAITING {
            fail(&self.failure, "the disk could not keep up".into());
            return;
        }
        self.waiting.fetch_add(1, Ordering::SeqCst);
        let sent = self.writer.as_ref().is_some_and(|w| w.send(chunk).is_ok());
        if !sent {
            self.waiting.fetch_sub(1, Ordering::SeqCst);
            fail(&self.failure, "the replay writer stopped".into());
        }
    }
}

fn write_chunks(
    folder: &Path,
    inbox: &Receiver<Arc<Chunk>>,
    waiting: &AtomicUsize,
    failure: &Mutex<Option<String>>,
) {
    static NEXT: AtomicU64 = AtomicU64::new(0);
    for chunk in inbox {
        if locked(failure).is_none() {
            let name = format!(
                "{PREFIX}{}-{}{SUFFIX}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::SeqCst)
            );
            if let Err(error) = chunk.spill(&folder.join(name)) {
                fail(
                    failure,
                    format!("the replay file could not be written: {error}"),
                );
            }
        }
        waiting.fetch_sub(1, Ordering::SeqCst);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{Duration, Instant};

    fn scratch(name: &str) -> std::path::PathBuf {
        let dir =
            std::env::temp_dir().join(format!("naddle-payload-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        dir
    }

    fn files(dir: &Path) -> usize {
        std::fs::read_dir(dir).map_or(0, Iterator::count)
    }

    fn until(mut done: impl FnMut() -> bool) {
        let end = Instant::now() + Duration::from_secs(10);
        while !done() {
            assert!(Instant::now() < end, "timed out");
            std::thread::sleep(Duration::from_millis(10));
        }
    }

    /// Packets of 100 bytes, ten to a chunk.
    fn packet(n: u8) -> Payload {
        vec![n; 100].into()
    }

    #[test]
    fn bytes_read_the_same_before_and_after_writing() {
        let dir = scratch("round-trip");
        let mut store = DiskStore::open_with(&dir, 1000);
        let placed: Vec<_> = (0..25).map(|n| store.place(packet(n))).collect();
        until(|| placed[..20].iter().all(|p| p.resident() == 0));
        for (n, payload) in placed.iter().enumerate() {
            assert_eq!(&*payload.read().unwrap(), &[n as u8; 100][..]);
        }
        // The last five are still in the chunk being filled.
        assert_eq!(placed[24].resident(), 100);
        assert!(store.failure().is_none());
        drop(placed);
        until(|| files(&dir) == 0);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn files_go_when_the_last_reference_does() {
        let dir = scratch("delete");
        let mut store = DiskStore::open_with(&dir, 1000);
        let placed: Vec<_> = (0..10).map(|n| store.place(packet(n))).collect();
        let kept = placed[3].clone();
        until(|| kept.resident() == 0);
        assert_eq!(files(&dir), 1);
        drop(placed);
        assert_eq!(files(&dir), 1, "one packet still holds the chunk");
        assert_eq!(&*kept.read().unwrap(), &[3u8; 100][..]);
        drop(kept);
        assert_eq!(files(&dir), 0);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn an_unwritable_folder_keeps_packets_in_memory_and_says_so() {
        let blocker = scratch("blocked");
        std::fs::write(&blocker, b"a file, not a folder").unwrap();
        let mut store = DiskStore::open_with(&blocker.join("replay"), 1000);
        assert!(store.failure().is_some());
        let placed: Vec<_> = (0..25).map(|n| store.place(packet(n))).collect();
        assert!(placed.iter().all(|p| p.resident() == 100));
        assert_eq!(&*placed[7].read().unwrap(), &[7u8; 100][..]);
        let _ = std::fs::remove_file(&blocker);
    }

    #[test]
    fn a_failing_write_keeps_that_chunk_and_later_packets_in_memory() {
        let dir = scratch("write-fails");
        let mut store = DiskStore::open_with(&dir, 1000);
        // Removing the folder makes the first file creation fail.
        std::fs::remove_dir_all(&dir).unwrap();
        let first: Vec<_> = (0..10).map(|n| store.place(packet(n))).collect();
        until(|| store.failure().is_some());
        let later = store.place(packet(99));
        assert_eq!(later.resident(), 100);
        assert!(first.iter().all(|p| p.resident() == 100));
        assert_eq!(&*first[9].read().unwrap(), &[9u8; 100][..]);
    }

    #[test]
    fn a_clip_job_still_reads_after_the_buffer_evicted_its_pictures() {
        use crate::{ClipJob, ReplayBuffer, VideoFrame};
        let dir = scratch("job");
        let mut store = DiskStore::open_with(&dir, 1000);
        let mut replay = ReplayBuffer::new(Duration::from_secs(600), 2).with_memory_limit(1000);
        let make = |store: &mut DiskStore, n: u64| VideoFrame {
            start: Duration::from_millis(n * 500),
            duration: Duration::from_millis(500),
            keyframe: n.is_multiple_of(2),
            data: store.place(vec![n as u8; 100].into()),
        };
        for n in 0..6 {
            replay.push_video(make(&mut store, n)).unwrap();
        }
        let (job, _): (ClipJob, _) = replay.save_last(Duration::from_secs(600)).unwrap();
        let first = job.video.len();
        // Later capture pushes the saved pictures out of the buffer, and out of memory.
        for n in 6..60 {
            // Chunks this small would fill the queue at once, which counts as a slow disk.
            until(|| store.waiting.load(Ordering::SeqCst) == 0);
            replay.push_video(make(&mut store, n)).unwrap();
        }
        until(|| job.video.iter().all(|f| f.data.resident() == 0));
        assert_eq!(first, 6);
        for (n, frame) in job.video.iter().enumerate() {
            assert_eq!(&*frame.data.read().unwrap(), &[n as u8; 100][..]);
        }
        drop((job, replay, store));
        until(|| files(&dir) == 0);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn leftovers_are_cleaned_up_but_other_files_are_not() {
        let dir = scratch("stale");
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("naddle-replay-1-0.bin"), b"old").unwrap();
        std::fs::write(dir.join("notes.txt"), b"mine").unwrap();
        let _store = DiskStore::open_with(&dir, 1000);
        assert!(!dir.join("naddle-replay-1-0.bin").exists());
        assert!(dir.join("notes.txt").exists());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(windows)]
    #[test]
    fn a_file_in_use_survives_clean_up() {
        let dir = scratch("in-use");
        let mut first = DiskStore::open_with(&dir, 1000);
        let placed: Vec<_> = (0..10).map(|n| first.place(packet(n))).collect();
        until(|| placed[0].resident() == 0);
        let _second = DiskStore::open_with(&dir, 1000);
        assert_eq!(files(&dir), 1);
        assert_eq!(&*placed[5].read().unwrap(), &[5u8; 100][..]);
        drop(placed);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
