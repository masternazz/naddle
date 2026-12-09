mod common;
use common::scratch;
use naddle_core::{
    ClipInfo, ClipTrack, Favorites, clip_inside, clip_key, read_info, remember_length, rename_clip,
    restore, scan, trash, unused_path, write_info,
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
        ..ClipInfo::default()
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
    assert_eq!(
        (info.length, info.edited_from, info.session),
        (None, None, false)
    );
}

#[test]
fn a_damaged_favorites_list_is_restored_with_its_newest_favorite_or_is_an_error() {
    let root = scratch("favorites");
    let path = root.join("favorites.json");
    assert!(Favorites::load(&path).unwrap().clips.is_empty());
    let mut list = Favorites::default();
    for name in ["Game/old.mp4", "Game/just set.mp4"] {
        list.clips.insert(name.into());
        list.save(&path).unwrap();
    }
    fs::write(&path, b"{ torn").unwrap();
    assert_eq!(Favorites::load(&path).unwrap().clips, list.clips);
    // The damaged file is now set aside, so the list itself is missing.
    assert!(!path.exists());
    assert_eq!(Favorites::load(&path).unwrap().clips, list.clips);
    // Nothing left to trust: never an empty list, however often it is asked.
    fs::write(root.join("favorites.json.copy"), b"").unwrap();
    for _ in 0..2 {
        assert!(Favorites::load(&path).is_err());
    }
    // A list from before there were copies.
    let older = root.join("older.json");
    fs::write(&older, b"").unwrap();
    for _ in 0..2 {
        assert!(Favorites::load(&older).is_err());
    }
    let _ = fs::remove_dir_all(&root);
}

#[test]
fn rename_clip_moves_companions_and_numbers_duplicates() {
    let (root, clip) = library("rename");
    let thumb = naddle_core::thumbnail_path(&clip).unwrap();
    fs::create_dir_all(thumb.parent().unwrap()).unwrap();
    fs::write(&thumb, b"jpg").unwrap();
    let info = ClipInfo {
        markers: vec![Duration::from_secs(2)],
        tracks: Vec::new(),
        ..ClipInfo::default()
    };
    write_info(&clip, &info).unwrap();

    let renamed = rename_clip(&clip, "insane clutch").unwrap();
    assert_eq!(renamed, root.join("Game").join("insane clutch.mp4"));
    assert!(!clip.exists());
    assert!(!thumb.exists());
    assert!(naddle_core::thumbnail_path(&renamed).unwrap().is_file());
    assert_eq!(read_info(&renamed), info);

    let second = root.join("Game").join("two.mp4");
    fs::write(&second, b"clip2").unwrap();
    let renamed2 = rename_clip(&second, "insane clutch").unwrap();
    assert_eq!(renamed2, root.join("Game").join("insane clutch (2).mp4"));
}

#[test]
fn the_length_and_the_original_are_kept_and_listed() {
    let (root, clip) = library("length");
    let info = ClipInfo {
        length: Some(Duration::from_millis(30_500)),
        edited_from: Some("zero.mp4".into()),
        session: true,
        ..ClipInfo::default()
    };
    write_info(&clip, &info).unwrap();
    assert_eq!(read_info(&clip), info);
    let listed = scan(&root, &Favorites::default()).unwrap();
    let entry = listed.iter().find(|c| c.path == clip).unwrap();
    assert_eq!(entry.length_ms, Some(30_500));
    assert_eq!(entry.edited_from.as_deref(), Some("zero.mp4"));
    // A clip without an info file has neither.
    let loose = listed.iter().find(|c| c.game == "Other").unwrap();
    assert_eq!(
        (loose.length_ms, loose.edited_from.as_deref()),
        (None, None)
    );
}

#[test]
fn an_empty_info_writes_no_file() {
    let (_, clip) = library("noinfo");
    write_info(&clip, &ClipInfo::default()).unwrap();
    assert!(!naddle_core::marker_path(&clip).unwrap().exists());
}

#[test]
fn renaming_to_the_same_name_or_other_capitals_is_not_a_clash() {
    let (_, clip) = library("rename-same");
    assert_eq!(rename_clip(&clip, "one").unwrap(), clip);
    let capital = rename_clip(&clip, "One").unwrap();
    assert_eq!(capital.file_name().unwrap(), "One.mp4");
    let names: Vec<_> = fs::read_dir(clip.parent().unwrap())
        .unwrap()
        .map(|entry| entry.unwrap().file_name())
        .collect();
    assert!(names.iter().any(|name| name == "One.mp4"), "{names:?}");
}

#[test]
fn edits_and_the_favorite_follow_a_renamed_original() {
    let (root, clip) = library("rename-links");
    let edit = root.join("Game").join("one edited.mp4");
    fs::write(&edit, b"edit").unwrap();
    let link = ClipInfo {
        edited_from: Some("one.mp4".into()),
        ..ClipInfo::default()
    };
    write_info(&edit, &link).unwrap();
    let mut favorites = Favorites::default();
    favorites.clips.insert(clip_key(&clip));

    let renamed = rename_clip(&clip, "ace").unwrap();
    assert_eq!(read_info(&edit).edited_from.as_deref(), Some("ace.mp4"));
    assert!(favorites.moved(&clip, &renamed));
    assert!(favorites.clips.contains(&clip_key(&renamed)));
    assert!(!favorites.clips.contains(&clip_key(&clip)));
    // Not a favorite: nothing changes.
    assert!(!favorites.moved(&edit, &root.join("Game").join("other.mp4")));
}

#[test]
fn remembering_a_length_keeps_the_markers_and_only_fills_a_gap() {
    let (_, clip) = library("remember");
    let info = ClipInfo {
        markers: vec![Duration::from_secs(5)],
        ..ClipInfo::default()
    };
    write_info(&clip, &info).unwrap();
    remember_length(&clip, Duration::from_secs(30));
    let read = read_info(&clip);
    assert_eq!(read.markers, info.markers);
    assert_eq!(read.length, Some(Duration::from_secs(30)));
    remember_length(&clip, Duration::from_secs(99));
    assert_eq!(read_info(&clip).length, Some(Duration::from_secs(30)));
}

#[test]
fn remembering_a_length_writes_a_new_file_but_never_replaces_an_unreadable_one() {
    let (_, clip) = library("remember2");
    remember_length(&clip, Duration::from_secs(7));
    assert_eq!(read_info(&clip).length, Some(Duration::from_secs(7)));

    let (_, other) = library("remember3");
    let path = naddle_core::marker_path(&other).unwrap();
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(&path, "not json {").unwrap();
    remember_length(&other, Duration::from_secs(7));
    assert_eq!(fs::read(&path).unwrap(), b"not json {");
}
