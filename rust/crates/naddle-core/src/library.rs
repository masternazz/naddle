//! The clip folder: listing, favorites and a trash that never deletes.
//!
//! Layout: `<root>/<game>/<clip>.mp4`, with trashed clips under `<root>/.trash/<game>/`.

use crate::storage::sibling;
use crate::{Document, LocalStore, StoreError};
use serde::{Deserialize, Serialize};
use std::collections::BTreeSet;
use std::ffi::OsStr;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{Duration, UNIX_EPOCH};

const TRASH: &str = ".trash";
const THUMBS: &str = ".thumbs";
const MARKERS: &str = ".markers";
const MARKER_FILE_VERSION: u64 = 1;
/// Raised when thumbnails are taken from another moment, so every one is made again once.
const THUMBNAIL_VERSION: u32 = 2;
/// A saved replay ends where its key was pressed; the moment is usually just before that.
const BEFORE_THE_KEY: Duration = Duration::from_secs(3);

#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ClipFile {
    pub path: PathBuf,
    pub name: String,
    pub game: String,
    pub bytes: u64,
    pub modified_ms: u64,
    pub favorite: bool,
    pub trashed: bool,
    /// From the info file; `None` until Naddle has read the clip once.
    pub length_ms: Option<u64>,
    /// The file name of the clip this one was edited from, in the same folder.
    pub edited_from: Option<String>,
}

/// Favorites, remembered by `game/file` so they follow a moved clip folder.
#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct Favorites {
    pub schema_version: u64,
    pub clips: BTreeSet<String>,
}

impl Default for Favorites {
    fn default() -> Self {
        Self {
            schema_version: Self::SCHEMA_VERSION,
            clips: BTreeSet::new(),
        }
    }
}

impl Document for Favorites {
    const SCHEMA_VERSION: u64 = 1;

    fn validate(&self) -> Result<(), String> {
        Ok(())
    }
}

impl Favorites {
    /// The list at `path`, or its copy when the list is damaged or gone. A list that never was is
    /// empty; one that was and cannot be read is an error, since an empty list protects nothing.
    /// `.bak` is not used: it is one change behind, so the newest favorite may not be in it.
    pub fn load(path: &Path) -> Result<Self, StoreError> {
        let error = match LocalStore::load(path) {
            Err(StoreError::Io(error)) if error.kind() == io::ErrorKind::NotFound => {
                StoreError::Io(error)
            }
            Err(error @ StoreError::Corrupt { .. }) => error,
            other => return other,
        };
        let copy = sibling(path, ".copy");
        if let Ok(list) = LocalStore::load(&copy) {
            return Ok(list);
        }
        let traces = [".bak", ".corrupt-1", ".copy", ".copy.corrupt-1"];
        if traces.iter().any(|end| sibling(path, end).exists()) {
            return Err(error);
        }
        Ok(Self::default())
    }

    /// The copy is written first, so it is never behind the list.
    pub fn save(&self, path: &Path) -> Result<(), StoreError> {
        LocalStore::save_atomic(&sibling(path, ".copy"), self)?;
        LocalStore::save_atomic(path, self)
    }

    /// Keeps the favorite of a clip that got a new name. True when it was one.
    pub fn moved(&mut self, from: &Path, to: &Path) -> bool {
        let was = self.clips.remove(&clip_key(from));
        if was {
            self.clips.insert(clip_key(to));
        }
        was
    }
}

fn is_clip(path: &Path) -> bool {
    path.extension()
        .and_then(OsStr::to_str)
        .is_some_and(|e| e.eq_ignore_ascii_case("mp4"))
        && path.is_file()
}

fn name_of(path: Option<&OsStr>) -> String {
    path.map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_default()
}

/// The favorite key of a clip, whether or not it is in the trash.
pub fn clip_key(path: &Path) -> String {
    let game = name_of(path.parent().and_then(Path::file_name));
    format!("{game}/{}", name_of(path.file_name()))
}

/// Where a clip's thumbnail is kept: `<folder>/.thumbs/<clip file name>.<version>.jpg`.
pub fn thumbnail_path(clip: &Path) -> Option<PathBuf> {
    let folder = clip.parent()?;
    let name = clip.file_name()?.to_string_lossy();
    Some(
        folder
            .join(THUMBS)
            .join(format!("{name}.{THUMBNAIL_VERSION}.jpg")),
    )
}

/// The moment a clip's thumbnail shows. A replay as saved: its last marker, else about 3 s
/// before the end, where the key was pressed. A long recording or an edit: a third of the way in.
pub fn thumbnail_at(length: Duration, info: &ClipInfo) -> Duration {
    if info.session || info.edited_from.is_some() {
        return length / 3;
    }
    match info.markers.iter().max() {
        Some(&last) if last <= length => last,
        _ => length.saturating_sub(BEFORE_THE_KEY),
    }
}

/// Where a clip's markers are kept: `<folder>/.markers/<clip file name>.json`.
pub fn marker_path(clip: &Path) -> Option<PathBuf> {
    let folder = clip.parent()?;
    let name = clip.file_name()?.to_string_lossy();
    Some(folder.join(MARKERS).join(format!("{name}.json")))
}

/// The files kept beside a clip that move with it.
pub(crate) fn companion_paths(clip: &Path) -> Vec<PathBuf> {
    [thumbnail_path(clip), marker_path(clip)]
        .into_iter()
        .flatten()
        .collect()
}

/// One sound channel of a clip, in file order after the mix. The MP4 has no track names.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ClipTrack {
    pub name: String,
    #[serde(default = "yes")]
    pub in_mix: bool,
    #[serde(default = "hundred")]
    pub volume_percent: u16,
}

fn yes() -> bool {
    true
}

fn hundred() -> u16 {
    100
}

/// What is kept beside a clip: its markers, the channels that made its tracks, how long it plays,
/// which clip it was edited from and whether it is a long recording.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ClipInfo {
    pub markers: Vec<Duration>,
    pub tracks: Vec<ClipTrack>,
    /// Written at save, at edit, or the first time a thumbnail is made.
    pub length: Option<Duration>,
    /// The file name (`x.mp4`) of the original, in the same folder.
    pub edited_from: Option<String>,
    /// A long recording, not a saved replay.
    pub session: bool,
}

#[derive(Serialize, Deserialize)]
struct InfoFile {
    version: u64,
    /// Seconds from the start of the clip.
    #[serde(default)]
    markers: Vec<f64>,
    #[serde(default)]
    tracks: Vec<ClipTrack>,
    /// The length in seconds. Files from before 0.6 have none.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    seconds: Option<f64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    edited_from: Option<String>,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    session: bool,
}

/// Writes the info file for a clip. A clip with nothing to keep gets none.
pub fn write_info(clip: &Path, info: &ClipInfo) -> io::Result<()> {
    let Some(path) = marker_path(clip) else {
        return Ok(());
    };
    if *info == ClipInfo::default() {
        return Ok(());
    }
    let file = InfoFile {
        version: MARKER_FILE_VERSION,
        markers: info.markers.iter().map(Duration::as_secs_f64).collect(),
        tracks: info.tracks.clone(),
        seconds: info.length.map(|length| length.as_secs_f64()),
        edited_from: info.edited_from.clone(),
        session: info.session,
    };
    if let Some(folder) = path.parent() {
        fs::create_dir_all(folder)?;
    }
    let text = serde_json::to_string(&file).map_err(io::Error::other)?;
    fs::write(path, text)
}

/// The info of a clip. Missing or unreadable files give nothing, and so do files written by a
/// version this build does not know. Files from before tracks were kept have only markers.
pub fn read_info(clip: &Path) -> ClipInfo {
    parse_info(clip).unwrap_or_default()
}

/// Records the clip's length in its info file if it is not known yet, keeping the rest. Does
/// nothing when the file exists but cannot be read, so a half-written or newer file is never
/// replaced by one holding only the length.
pub fn remember_length(clip: &Path, length: Duration) {
    if length.is_zero() {
        return;
    }
    let exists = marker_path(clip).is_some_and(|path| path.exists());
    let mut info = match parse_info(clip) {
        Some(info) => info,
        None if exists => return,
        None => ClipInfo::default(),
    };
    if info.length.is_none() {
        info.length = Some(length);
        let _ = write_info(clip, &info);
    }
}

fn parse_info(clip: &Path) -> Option<ClipInfo> {
    let text = marker_path(clip).and_then(|path| fs::read_to_string(path).ok())?;
    let file = serde_json::from_str::<InfoFile>(&text).ok()?;
    if file.version != MARKER_FILE_VERSION {
        return None;
    }
    Some(ClipInfo {
        markers: file
            .markers
            .into_iter()
            .filter_map(|seconds| Duration::try_from_secs_f64(seconds).ok())
            .collect(),
        tracks: file.tracks,
        length: file
            .seconds
            .and_then(|seconds| Duration::try_from_secs_f64(seconds).ok()),
        edited_from: file.edited_from,
        session: file.session,
    })
}

/// A thumbnail older than its clip was made from an earlier file and must be made again.
pub fn thumbnail_is_current(clip: &Path) -> bool {
    let Some(thumb) = thumbnail_path(clip) else {
        return false;
    };
    match (
        clip.metadata().and_then(|m| m.modified()),
        thumb.metadata().and_then(|m| m.modified()),
    ) {
        (Ok(clip_time), Ok(thumb_time)) => thumb_time >= clip_time,
        _ => false,
    }
}

/// Newest first. Clips directly in the root are listed under "Other".
pub fn scan(root: &Path, favorites: &Favorites) -> io::Result<Vec<ClipFile>> {
    let mut found = Vec::new();
    if !root.exists() {
        return Ok(found);
    }
    let mut add = |path: PathBuf, game: &str, trashed: bool| {
        if !is_clip(&path) {
            return;
        }
        let Ok(metadata) = path.metadata() else {
            return;
        };
        let modified_ms = metadata
            .modified()
            .ok()
            .and_then(|time| time.duration_since(UNIX_EPOCH).ok())
            .map_or(0, |since| since.as_millis() as u64);
        // One small file read per clip per listing; cache by modified time if that gets slow.
        let info = read_info(&path);
        found.push(ClipFile {
            name: name_of(path.file_stem()),
            game: game.into(),
            bytes: metadata.len(),
            modified_ms,
            favorite: favorites.clips.contains(&clip_key(&path)),
            trashed,
            length_ms: info.length.map(|length| length.as_millis() as u64),
            edited_from: info.edited_from,
            path,
        });
    };
    for (base, trashed) in [(root.to_path_buf(), false), (root.join(TRASH), true)] {
        if !base.is_dir() {
            continue;
        }
        for entry in fs::read_dir(&base)? {
            let path = entry?.path();
            if path.is_dir() {
                let game = name_of(path.file_name());
                // Dot folders hold the trash and thumbnails, never clips.
                if !game.starts_with('.') {
                    for clip in fs::read_dir(&path)? {
                        add(clip?.path(), &game, trashed);
                    }
                }
            } else {
                add(path, "Other", trashed);
            }
        }
    }
    found.sort_by(|a, b| {
        b.modified_ms
            .cmp(&a.modified_ms)
            .then_with(|| a.path.cmp(&b.path))
    });
    Ok(found)
}

/// Checks that `path` is an existing clip inside `root`, resolving links and `..`. Anything a
/// page asks to change goes through this.
pub fn clip_inside(root: &Path, path: &Path) -> io::Result<PathBuf> {
    let refused = || {
        io::Error::new(
            io::ErrorKind::PermissionDenied,
            "that file is not a clip in the clip folder",
        )
    };
    let root = root.canonicalize()?;
    let real = path.canonicalize()?;
    if real.starts_with(&root) && is_clip(&real) {
        Ok(path.to_path_buf())
    } else {
        Err(refused())
    }
}

/// A path in `folder` that nothing occupies, numbering the name if needed.
pub fn unused_path(folder: &Path, name: &str, extension: &str) -> PathBuf {
    let plain = folder.join(format!("{name}.{extension}"));
    if !plain.exists() {
        return plain;
    }
    (2u32..)
        .map(|n| folder.join(format!("{name} ({n}).{extension}")))
        .find(|candidate| !candidate.exists())
        .expect("an unused name exists")
}

fn move_to(path: &Path, folder: &Path) -> io::Result<PathBuf> {
    fs::create_dir_all(folder)?;
    let target = unused_path(folder, &name_of(path.file_stem()), "mp4");
    fs::rename(path, &target)?;
    for (old, new) in companion_paths(path).iter().zip(companion_paths(&target)) {
        move_companion(old, &new);
    }
    Ok(target)
}

/// A companion file follows its clip. Without one, any file already at the new name is removed, so
/// a leftover from an older clip cannot be shown for this one.
fn move_companion(old: &Path, new: &Path) {
    if old.is_file() {
        if let Some(folder) = new.parent() {
            let _ = fs::create_dir_all(folder);
        }
        if fs::rename(old, new).is_err() {
            let _ = fs::remove_file(old);
        }
    } else {
        let _ = fs::remove_file(new);
    }
}

pub fn trash(root: &Path, path: &Path) -> io::Result<PathBuf> {
    let path = clip_inside(root, path)?;
    let parent = path.parent().unwrap_or(root);
    if path.starts_with(root.join(TRASH)) {
        return Ok(path);
    }
    let game = if parent == root {
        OsStr::new("Other")
    } else {
        parent.file_name().unwrap_or(OsStr::new("Other"))
    };
    move_to(&path, &root.join(TRASH).join(game))
}

pub fn restore(root: &Path, path: &Path) -> io::Result<PathBuf> {
    let path = clip_inside(root, path)?;
    if !path.starts_with(root.join(TRASH)) {
        return Ok(path);
    }
    let game = path.parent().and_then(Path::file_name).unwrap_or_default();
    move_to(&path, &root.join(game))
}

/// Renames `path` within its folder to `new_stem.mp4` (numbering if another clip has that name)
/// and moves its thumbnail and info file along. Edits made from it are told its new name.
pub fn rename_clip(path: &Path, new_stem: &str) -> io::Result<PathBuf> {
    let folder = path
        .parent()
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "clip path has no folder"))?;
    let wanted = folder.join(format!("{new_stem}.mp4"));
    // Its own name, or its own name in other capitals, is not taken by another clip.
    let target = if wanted.as_os_str().eq_ignore_ascii_case(path.as_os_str()) {
        wanted
    } else {
        unused_path(folder, new_stem, "mp4")
    };
    if target.as_os_str() == path.as_os_str() {
        return Ok(path.to_path_buf());
    }
    fs::rename(path, &target)?;
    for (old, new) in companion_paths(path).iter().zip(companion_paths(&target)) {
        move_companion(old, &new);
    }
    if let (Some(old), Some(new)) = (path.file_name(), target.file_name()) {
        relink_edits(folder, &old.to_string_lossy(), &new.to_string_lossy());
    }
    Ok(target)
}

/// Edits name their original by file name; this follows a rename of it.
fn relink_edits(folder: &Path, old: &str, new: &str) {
    let Ok(entries) = fs::read_dir(folder.join(MARKERS)) else {
        return;
    };
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        let Some(clip) = name.strip_suffix(".json").map(|stem| folder.join(stem)) else {
            continue;
        };
        let mut info = read_info(&clip);
        if info.edited_from.as_deref() == Some(old) {
            info.edited_from = Some(new.into());
            let _ = write_info(&clip, &info);
        }
    }
}
