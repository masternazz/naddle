mod common;
use common::scratch;
use naddle_core::{
    ClipInfo, ClipTrack, Favorites, clip_inside, clip_key, markers_after_trim, read_info, restore,
    scan, trash, unused_path, write_info,
};
use std::fs;
use std::path::PathBuf;
use std::time::Duration;

fn library(name: &str) -> (PathBuf, PathBuf) {
    let root = scratch(name).join("clips");
    let clip = root.join("Game").join("one.mp4");
    fs::create_dir_all(clip.parent().unwrap()).unwrap();
    fs::write(&clip, b"clip").unwrap();
    fs::write(root.join("loose.mp4"), b"x").unwrap();
    fs::write(root.join("Game").join("half.mp4.partial"), b"x").unwrap();
    fs::write(root.join("notes.txt"), b"x").unwrap();
    (root, clip)
}

#[test]
fn lists_clips_by_game_and_nothing_else() {
    let (root, clip) = library("scan");
    let mut favorites = Favorites::default();
    favorites.clips.insert(clip_key(&clip));
    let found = scan(&root, &favorites).unwrap();
    let mut games: Vec<_> = found
        .iter()
        .map(|c| (c.game.as_str(), c.favorite))
        .collect();
    games.sort();
    assert_eq!(games, [("Game", true), ("Other", false)]);
    assert!(scan(&root.join("missing"), &favorites).unwrap().is_empty());
}

#[test]
fn trash_and_restore_move_the_bytes_and_keep_the_favorite() {
    let (root, clip) = library("trash");
    let mut favorites = Favorites::default();
    favorites.clips.insert(clip_key(&clip));

    let binned = trash(&root, &clip).unwrap();
    assert!(!clip.exists());
    assert_eq!(fs::read(&binned).unwrap(), b"clip");
    let listed = scan(&root, &favorites).unwrap();
    let entry = listed.iter().find(|c| c.path == binned).unwrap();
    assert!(entry.trashed && entry.favorite);

    // Something else took the old name meanwhile; neither file is overwritten.
    fs::write(&clip, b"newer").unwrap();
    let back = restore(&root, &binned).unwrap();
    assert_ne!(back, clip);
    assert_eq!(fs::read(back).unwrap(), b"clip");
    assert_eq!(fs::read(clip).unwrap(), b"newer");
}

#[test]
fn refuses_paths_outside_the_clip_folder() {
    let (root, _) = library("escape");
    let outside = root.parent().unwrap().join("secret.mp4");
    fs::write(&outside, b"private").unwrap();
    for path in [
        outside.clone(),
        root.join("..").join("secret.mp4"),
        root.join("notes.txt"),
        root.join("Game"),
    ] {
        assert!(clip_inside(&root, &path).is_err(), "{}", path.display());
        assert!(trash(&root, &path).is_err());
    }
    assert_eq!(fs::read(outside).unwrap(), b"private");
}

#[test]
fn names_are_numbered_instead_of_overwritten() {
    let (root, clip) = library("names");
    let folder = clip.parent().unwrap();
    assert_eq!(
        unused_path(folder, "one", "mp4"),
        folder.join("one (2).mp4")
    );
    assert_eq!(unused_path(&root, "fresh", "mp4"), root.join("fresh.mp4"));
}

#[test]
fn markers_and_tracks_follow_their_clip_through_trash_and_restore() {
    let (root, clip) = library("markers");
    let info = ClipInfo {
        markers: vec![Duration::from_millis(12_500), Duration::from_secs(47)],
        tracks: vec![ClipTrack {
            name: "Music".into(),
            in_mix: false,
            volume_percent: 80,
        }],
    };
    write_info(&clip, &info).unwrap();
    assert_eq!(read_info(&clip), info);
    let trashed = trash(&root, &clip).unwrap();
    assert_eq!(read_info(&trashed), info);
    assert_eq!(read_info(&clip), ClipInfo::default());
    let restored = restore(&root, &trashed).unwrap();
    assert_eq!(read_info(&restored), info);
}

#[test]
fn an_old_marker_file_with_only_markers_still_loads() {
    let (_, clip) = library("oldmarkers");
    let path = naddle_core::marker_path(&clip).unwrap();
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, r#"{"version":1,"markers":[1.5]}"#).unwrap();
    let info = read_info(&clip);
    assert_eq!(info.markers, [Duration::from_millis(1_500)]);
    assert!(info.tracks.is_empty());
}

#[test]
fn markers_outside_a_trimmed_copy_are_dropped_and_the_rest_shift() {
    let ms = Duration::from_millis;
    let markers = [ms(100), ms(2_000), ms(4_000)];
    assert_eq!(
        markers_after_trim(&markers, ms(1_000), ms(3_000)),
        [ms(1_000)]
    );
}
