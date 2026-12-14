//! The clip editor's commands. The engine is in `naddle-windows`; this runs it off the window's
//! thread, keeps preview files in one folder and lets the page stop what it started.

use crate::commands::{Outcome, checked, load_config, text};
use naddle_core::{
    ClipInfo, ClipTrack, EditChoices, EditOutput, EditRequest, KeepRange, LocalStore, TrackEdit,
    edited_tracks, marker_path, move_markers, read_info, thumbnail_path, unused_path, write_info,
};
use naddle_ipc::data_dir;
use serde::Serialize;
use std::cell::Cell;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tauri::ipc::Channel;
use tauri::{AppHandle, Manager};

#[derive(Clone, Copy, PartialEq)]
enum Making {
    Export,
    Preview,
}

/// The stop switches of what is running now.
static ACTIVE: Mutex<Vec<(Making, Arc<AtomicBool>)>> = Mutex::new(Vec::new());
static EXPORTING: AtomicBool = AtomicBool::new(false);
/// The page needs no more than this many progress messages a second.
const PROGRESS_EVERY: Duration = Duration::from_millis(100);

/// Registered while a job runs, so `stop` can reach it.
struct Job(Arc<AtomicBool>);

impl Job {
    fn start(what: Making) -> Self {
        let flag = Arc::new(AtomicBool::new(false));
        ACTIVE.lock().unwrap().push((what, flag.clone()));
        Self(flag)
    }
}

impl Drop for Job {
    fn drop(&mut self) {
        ACTIVE
            .lock()
            .unwrap()
            .retain(|(_, f)| !Arc::ptr_eq(f, &self.0));
    }
}

fn stop(what: Making) {
    for (kind, flag) in ACTIVE.lock().unwrap().iter() {
        if *kind == what {
            flag.store(true, Ordering::Relaxed);
        }
    }
}

/// Preview files live here, apart from the clips.
fn preview_folder() -> Outcome<PathBuf> {
    Ok(data_dir().map_err(text)?.join("edit"))
}

fn empty(folder: &std::path::Path) {
    if let Ok(entries) = std::fs::read_dir(folder) {
        for entry in entries.flatten() {
            let _ = std::fs::remove_file(entry.path());
        }
    }
}

/// At start: an empty preview folder that the page may play from.
pub fn prepare_previews(app: &AppHandle) -> Outcome<()> {
    let folder = preview_folder()?;
    std::fs::create_dir_all(&folder).map_err(text)?;
    empty(&folder);
    app.asset_protocol_scope()
        .allow_directory(&folder, true)
        .map_err(text)
}

#[derive(Serialize)]
pub struct Details {
    seconds: f64,
    keyframes: Vec<f64>,
    has_mix: bool,
    tracks: Vec<ClipTrack>,
}

#[tauri::command]
pub async fn clip_details(path: PathBuf) -> Outcome<Details> {
    let (_, clip) = checked(&path)?;
    tauri::async_runtime::spawn_blocking(move || {
        naddle_windows::clip_details(&clip)
            .map(|d| Details {
                seconds: d.seconds,
                keyframes: d.keyframes,
                has_mix: d.has_mix,
                tracks: d.tracks,
            })
            .map_err(text)
    })
    .await
    .map_err(text)?
}

#[derive(Serialize)]
pub struct Preview {
    file: PathBuf,
    peaks: Vec<u8>,
}

#[tauri::command]
pub async fn track_preview(
    path: PathBuf,
    track: usize,
    clean_voice: bool,
    mono: bool,
) -> Outcome<Preview> {
    let (_, clip) = checked(&path)?;
    let folder = preview_folder()?;
    tauri::async_runtime::spawn_blocking(move || {
        let job = Job::start(Making::Preview);
        let reserve = load_config()?.defaults.reserve_bytes;
        // The page plays the volume and the balance itself; these two need the file.
        let edit = TrackEdit {
            volume_percent: 100,
            in_mix: true,
            muted: false,
            clean_voice,
            mono,
            balance: 0,
        };
        naddle_windows::track_preview(&clip, track, &edit, &folder, reserve, &job.0)
            .map(|p| Preview {
                file: p.file,
                peaks: p.peaks,
            })
            .map_err(text)
    })
    .await
    .map_err(text)?
}

/// Lets go of the one-export-at-a-time lock however the export ends.
struct Exporting;

impl Drop for Exporting {
    fn drop(&mut self) {
        EXPORTING.store(false, Ordering::SeqCst);
    }
}

/// Makes `<name> edited.mp4` (or `<name> shared.mp4`) beside the clip and gives its path. The original is not touched.
#[tauri::command]
pub async fn export_edit(
    path: PathBuf,
    request: EditRequest,
    on_progress: Channel<f32>,
) -> Outcome<PathBuf> {
    let (_, clip) = checked(&path)?;
    if EXPORTING.swap(true, Ordering::SeqCst) {
        return Err("another clip is still being made".into());
    }
    let _exporting = Exporting;
    tauri::async_runtime::spawn_blocking(move || {
        let job = Job::start(Making::Export);
        let info = read_info(&clip);
        let (has_mix, tracks) = naddle_windows::sound_layout(&clip).map_err(text)?;
        let folder = clip.parent().ok_or("the clip has no folder")?;
        let stem = clip.file_stem().map(|s| s.to_string_lossy().into_owned());
        let shared = matches!(request.output, EditOutput::Share { .. });
        let target = unused_path(
            folder,
            &format!(
                "{} {}",
                stem.unwrap_or_default(),
                if shared { "shared" } else { "edited" }
            ),
            "mp4",
        );
        let last = Cell::new(None::<Instant>);
        let progress = |done: f32| {
            if done >= 1.0 || last.get().is_none_or(|t| t.elapsed() >= PROGRESS_EVERY) {
                last.set(Some(Instant::now()));
                let _ = on_progress.send(done);
            }
        };
        let kept = naddle_windows::export_edit(&clip, &target, &request, &progress, &job.0)
            .map_err(text)?;
        // Files left at the new name would belong to some other clip.
        for stale in [thumbnail_path(&target), marker_path(&target)]
            .into_iter()
            .flatten()
        {
            let _ = std::fs::remove_file(stale);
        }
        // A shared clip has one mixed track that is not a channel, so it lists none.
        let tracks = if shared {
            Vec::new()
        } else {
            edited_tracks(&request, &tracks, has_mix)
        };
        let new = edit_info(&clip, &info, &kept, tracks);
        // Like a save, a failure to write the info does not fail the export.
        let _ = write_info(&target, &new);
        Ok(target)
    })
    .await
    .map_err(text)?
}

/// What the new clip keeps beside it: its markers moved to the kept parts, its tracks, its length,
/// and its original. An edit of an edit names the first original.
fn edit_info(clip: &Path, info: &ClipInfo, kept: &[KeepRange], tracks: Vec<ClipTrack>) -> ClipInfo {
    ClipInfo {
        markers: move_markers(&info.markers, kept),
        tracks,
        length: Duration::try_from_secs_f64(
            kept.iter().map(|part| part.end - part.start).sum::<f64>(),
        )
        .ok(),
        edited_from: info.edited_from.clone().or_else(|| {
            clip.file_name()
                .map(|name| name.to_string_lossy().into_owned())
        }),
        ..ClipInfo::default()
    }
}

/// Stops the new clip that is being made; nothing is left behind. The previews go on, since the
/// editor is still open.
#[tauri::command]
pub fn cancel_edit() {
    stop(Making::Export);
}

/// The editor is closed: its preview files are not needed, and one still being made removes its
/// own file when it stops.
#[tauri::command]
pub fn close_editor() -> Outcome<()> {
    stop(Making::Export);
    stop(Making::Preview);
    empty(&preview_folder()?);
    Ok(())
}

/// Remembers the editor's Save as for the next edit. The settings are read fresh and only this part
/// changes; the recorder is not asked to reload, since it does not use it.
#[tauri::command]
pub fn save_edit_choices(choices: EditChoices) -> Outcome<()> {
    choices.validate()?;
    let mut config = load_config()?;
    config.edit_choices = choices;
    LocalStore::save_atomic(&data_dir().map_err(text)?.join("config.json"), &config).map_err(text)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_edit_names_its_first_original_and_keeps_its_length() {
        let kept = [
            KeepRange {
                start: 1.0,
                end: 3.5,
            },
            KeepRange {
                start: 5.0,
                end: 6.0,
            },
        ];
        let source = ClipInfo {
            markers: vec![Duration::from_secs(2)],
            ..ClipInfo::default()
        };
        let first = edit_info(Path::new(r"C:\c\Game\one.mp4"), &source, &kept, Vec::new());
        assert_eq!(first.edited_from.as_deref(), Some("one.mp4"));
        assert_eq!(first.length, Some(Duration::from_millis(3_500)));
        assert_eq!(first.markers, [Duration::from_secs(1)]);
        // An edit of an edit names the first original, so the Library lists both there.
        let second = edit_info(
            Path::new(r"C:\c\Game\one edited.mp4"),
            &first,
            &kept,
            Vec::new(),
        );
        assert_eq!(second.edited_from.as_deref(), Some("one.mp4"));
    }

    #[test]
    fn cancelling_the_new_clip_leaves_the_previews_alone() {
        let (export, preview) = (Job::start(Making::Export), Job::start(Making::Preview));
        let stopped = |job: &Job| job.0.load(Ordering::Relaxed);
        cancel_edit();
        assert!(stopped(&export) && !stopped(&preview));
        stop(Making::Preview);
        assert!(stopped(&preview));
        drop((export, preview));
        assert!(ACTIVE.lock().unwrap().is_empty());
    }
}
