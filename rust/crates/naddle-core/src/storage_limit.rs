//! The storage limit: which of the oldest clips make way, and the loop that moves them to the
//! Recycle Bin. Nothing here deletes a file; the caller's `recycle` decides how a file leaves.

use crate::library::companion_paths;
use crate::{ClipFile, Favorites, scan};
use std::path::{Path, PathBuf};

/// The clips to move away, oldest first, so that what is left fits `limit_bytes`. The total is
/// every clip outside the trash, as the library shows it. Favorites, trashed clips and `newest`
/// (the one just saved) are never chosen. It stops as soon as the total fits.
pub fn clips_to_recycle(clips: &[ClipFile], newest: &Path, limit_bytes: u64) -> Vec<PathBuf> {
    let mut total: u64 = clips.iter().filter(|c| !c.trashed).map(|c| c.bytes).sum();
    let mut candidates: Vec<&ClipFile> = clips
        .iter()
        .filter(|c| !c.trashed && !c.favorite && c.path != newest)
        .collect();
    candidates.sort_by(|a, b| {
        a.modified_ms
            .cmp(&b.modified_ms)
            .then_with(|| a.path.cmp(&b.path))
    });
    let mut chosen = Vec::new();
    for clip in candidates {
        if total <= limit_bytes {
            break;
        }
        total = total.saturating_sub(clip.bytes);
        chosen.push(clip.path.clone());
    }
    chosen
}

/// What one pass did.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct Recycled {
    pub moved: usize,
    /// Clips that stayed where they are, with why.
    pub left: Vec<(PathBuf, String)>,
}

impl Recycled {
    /// What to tell the user; `None` when nothing needed doing.
    pub fn notice(&self) -> Option<String> {
        let plural = |n: usize| if n == 1 { "clip" } else { "clips" };
        match (self.moved, self.left.len()) {
            (0, 0) => None,
            (moved, 0) => Some(format!(
                "Storage limit: {moved} old {} moved to the Recycle Bin.",
                plural(moved)
            )),
            (moved, left) => Some(format!(
                "Storage limit: {moved} old {} moved to the Recycle Bin; {left} could not be moved \
                 and {} left where {} {}.",
                plural(moved),
                if left == 1 { "was" } else { "were" },
                if left == 1 { "it" } else { "they" },
                if left == 1 { "is" } else { "are" },
            )),
        }
    }
}

/// Moves one clip, then its thumbnail and info file, with `recycle`. The clip failing is the
/// error; a companion that stays behind is harmless.
fn recycle_clip(
    path: &Path,
    recycle: &mut impl FnMut(&Path) -> Result<(), String>,
) -> Result<(), String> {
    recycle(path)?;
    for companion in companion_paths(path).iter().filter(|p| p.is_file()) {
        let _ = recycle(companion);
    }
    Ok(())
}

/// Moves every clip in the trash, favorites too, to the Recycle Bin. `recycle` must fail rather
/// than delete for good; a clip it refuses stays in the trash.
pub fn empty_trash(root: &Path, mut recycle: impl FnMut(&Path) -> Result<(), String>) -> Recycled {
    let mut done = Recycled::default();
    let Ok(clips) = scan(root, &Favorites::default()) else {
        return done;
    };
    for clip in clips.into_iter().filter(|clip| clip.trashed) {
        match recycle_clip(&clip.path, &mut recycle) {
            Ok(()) => done.moved += 1,
            Err(why) => done.left.push((clip.path, why)),
        }
    }
    done
}

/// Brings the clip folder under `limit_bytes`. `recycle` moves one file to the Recycle Bin, and
/// must fail rather than delete for good. A clip it refuses stays, still counts toward the
/// total, and the next oldest is tried instead. Thumbnails and marker files follow their clip,
/// and stay with it if it could not move.
pub fn enforce_storage_limit(
    root: &Path,
    favorites: &Favorites,
    newest: &Path,
    limit_bytes: u64,
    mut recycle: impl FnMut(&Path) -> Result<(), String>,
) -> Recycled {
    let mut done = Recycled::default();
    let Ok(mut clips) = scan(root, favorites) else {
        return done;
    };
    loop {
        let plan = clips_to_recycle(&clips, newest, limit_bytes);
        if plan.is_empty() {
            return done;
        }
        for path in plan {
            match recycle_clip(&path, &mut recycle) {
                Ok(()) => {
                    done.moved += 1;
                    clips.retain(|c| c.path != path);
                }
                Err(why) => {
                    // Protected for the rest of this pass, but still in the total.
                    if let Some(clip) = clips.iter_mut().find(|c| c.path == path) {
                        clip.favorite = true;
                    }
                    done.left.push((path, why));
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{ClipInfo, write_info};
    use std::fs;

    fn clip(name: &str, bytes: u64, modified_ms: u64) -> ClipFile {
        ClipFile {
            path: PathBuf::from(format!("C:/clips/Game/{name}.mp4")),
            name: name.into(),
            game: "Game".into(),
            bytes,
            modified_ms,
            favorite: false,
            trashed: false,
            length_ms: None,
            edited_from: None,
        }
    }

    fn names(paths: &[PathBuf]) -> Vec<String> {
        paths
            .iter()
            .map(|p| p.file_stem().unwrap().to_string_lossy().into_owned())
            .collect()
    }

    #[test]
    fn oldest_go_first_and_it_stops_once_the_total_fits() {
        let clips = [
            clip("c", 10, 3),
            clip("a", 10, 1),
            clip("b", 10, 2),
            clip("d", 10, 4),
        ];
        let newest = clips[3].path.clone();
        assert!(clips_to_recycle(&clips, &newest, 40).is_empty());
        assert_eq!(names(&clips_to_recycle(&clips, &newest, 35)), ["a"]);
        assert_eq!(names(&clips_to_recycle(&clips, &newest, 20)), ["a", "b"]);
        assert_eq!(
            names(&clips_to_recycle(&clips, &newest, 0)),
            ["a", "b", "c"]
        );
    }

    #[test]
    fn favorites_trash_and_the_newest_are_never_chosen() {
        let mut clips = vec![
            clip("fav", 10, 1),
            clip("trashed", 10, 2),
            clip("old", 10, 3),
            clip("new", 10, 4),
        ];
        clips[0].favorite = true;
        clips[1].trashed = true;
        let newest = clips[3].path.clone();
        // The trash is not in the total: 30 bytes count, and `old` alone brings it to 20.
        assert_eq!(names(&clips_to_recycle(&clips, &newest, 20)), ["old"]);
        // Even a limit of zero leaves the protected ones.
        assert_eq!(names(&clips_to_recycle(&clips, &newest, 0)), ["old"]);
    }

    #[test]
    fn the_newest_is_kept_even_when_it_is_not_the_latest_by_time() {
        let clips = [clip("a", 10, 5), clip("b", 10, 1)];
        let newest = clips[1].path.clone();
        assert_eq!(names(&clips_to_recycle(&clips, &newest, 0)), ["a"]);
    }

    fn folder(tag: &str) -> PathBuf {
        let root = std::env::temp_dir().join(format!("naddle-limit-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("Game")).unwrap();
        root
    }

    fn write(root: &Path, name: &str, bytes: usize, age_s: u64) -> PathBuf {
        let path = root.join("Game").join(format!("{name}.mp4"));
        fs::write(&path, vec![0u8; bytes]).unwrap();
        let time = std::time::SystemTime::now() - std::time::Duration::from_secs(age_s);
        fs::File::options()
            .write(true)
            .open(&path)
            .unwrap()
            .set_modified(time)
            .unwrap();
        path
    }

    #[test]
    fn a_file_that_cannot_be_recycled_stays_and_companions_follow_the_ones_that_move() {
        let root = folder("pass");
        let (oldest, middle, newest) = (
            write(&root, "oldest", 10, 300),
            write(&root, "middle", 10, 200),
            write(&root, "newest", 10, 100),
        );
        let info = ClipInfo {
            markers: vec![std::time::Duration::from_secs(1)],
            tracks: vec![],
            ..ClipInfo::default()
        };
        write_info(&oldest, &info).unwrap();
        write_info(&middle, &info).unwrap();
        let mut seen = Vec::new();
        // Pretend the Recycle Bin refuses the oldest clip. Nothing is ever deleted here.
        let outcome = enforce_storage_limit(&root, &Favorites::default(), &newest, 10, |p| {
            seen.push(p.to_path_buf());
            if p == oldest {
                Err("no bin".into())
            } else {
                Ok(())
            }
        });
        assert_eq!(outcome.moved, 1);
        assert_eq!(outcome.left.len(), 1);
        assert!(outcome.notice().unwrap().contains("1 old clip moved"));
        // Oldest is tried first and left; the middle clip goes, then its marker file.
        assert_eq!(seen[0], oldest);
        assert_eq!(seen[1], middle);
        assert_eq!(seen[2], crate::marker_path(&middle).unwrap());
        assert_eq!(seen.len(), 3);
        // The fake moved nothing, so every file is still here, including the refused clip's.
        assert!(oldest.is_file() && newest.is_file());
        assert!(crate::marker_path(&oldest).unwrap().is_file());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn nothing_happens_under_the_limit() {
        let root = folder("under");
        let newest = write(&root, "a", 10, 10);
        let outcome = enforce_storage_limit(&root, &Favorites::default(), &newest, 100, |_| {
            panic!("nothing should move")
        });
        assert_eq!(outcome, Recycled::default());
        assert!(outcome.notice().is_none());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn emptying_the_trash_recycles_each_trashed_clip_with_its_companions() {
        let root = folder("empty");
        let kept = write(&root, "kept", 10, 100);
        let binned = write(&root, "binned", 10, 200);
        let refused = write(&root, "refused", 10, 300);
        let info = ClipInfo {
            markers: vec![std::time::Duration::from_secs(1)],
            ..ClipInfo::default()
        };
        write_info(&binned, &info).unwrap();
        let binned = crate::trash(&root, &binned).unwrap();
        let refused = crate::trash(&root, &refused).unwrap();
        let mut seen = Vec::new();
        // Nothing is ever deleted here: the fake only records what it was asked to move.
        let done = empty_trash(&root, |p| {
            seen.push(p.to_path_buf());
            if p == refused {
                Err("no bin".into())
            } else {
                Ok(())
            }
        });
        assert_eq!(done.moved, 1);
        assert_eq!(done.left, [(refused.clone(), "no bin".to_string())]);
        assert!(seen.contains(&binned) && seen.contains(&crate::marker_path(&binned).unwrap()));
        assert!(!seen.contains(&kept));
        assert!(kept.is_file() && binned.is_file() && refused.is_file());
        fs::remove_dir_all(&root).unwrap();
    }
}
