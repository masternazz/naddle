mod common;
use common::scratch;
use naddle_core::{Favorites, clip_inside, clip_key, restore, scan, trash, unused_path};
use std::fs;
use std::path::PathBuf;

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
