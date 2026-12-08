mod common;
use common::scratch;
use naddle_core::{
    ClipInfo, Favorites, restore, scan, thumbnail_at, thumbnail_is_current, thumbnail_path, trash,
};
use std::fs;
use std::path::Path;
use std::time::Duration;

fn write(path: &Path) {
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, b"x").unwrap();
}

#[test]
fn thumbnails_sit_in_a_dot_folder_beside_the_clip() {
    let clip = Path::new("clips/Game/one.mp4");
    assert_eq!(
        thumbnail_path(clip).unwrap(),
        Path::new("clips/Game/.thumbs/one.mp4.2.jpg")
    );
}

#[test]
fn dot_folders_are_never_listed_as_games() {
    let root = scratch("thumb-scan").join("clips");
    write(&root.join("Game").join("one.mp4"));
    write(&root.join("Game").join(".thumbs").join("one.mp4.2.jpg"));
    write(&root.join(".thumbs").join("stray.mp4"));
    let found = scan(&root, &Favorites::default()).unwrap();
    let games: Vec<_> = found.iter().map(|c| c.game.as_str()).collect();
    assert_eq!(games, ["Game"]);
}

#[test]
fn a_thumbnail_older_than_its_clip_is_not_current() {
    let root = scratch("thumb-stale").join("clips");
    let clip = root.join("Game").join("one.mp4");
    write(&clip);
    assert!(!thumbnail_is_current(&clip));
    let thumb = thumbnail_path(&clip).unwrap();
    write(&thumb);
    assert!(thumbnail_is_current(&clip));
}

#[test]
fn trash_and_restore_move_the_thumbnail_with_the_clip() {
    let root = scratch("thumb-move").join("clips");
    let clip = root.join("Game").join("one.mp4");
    write(&clip);
    write(&thumbnail_path(&clip).unwrap());

    let trashed = trash(&root, &clip).unwrap();
    assert!(!thumbnail_path(&clip).unwrap().exists());
    assert!(thumbnail_path(&trashed).unwrap().is_file());

    let back = restore(&root, &trashed).unwrap();
    assert!(thumbnail_path(&back).unwrap().is_file());
    assert!(!thumbnail_path(&trashed).unwrap().exists());
}

#[test]
fn a_clip_moved_without_a_thumbnail_does_not_inherit_a_stale_one() {
    let root = scratch("thumb-stray").join("clips");
    let clip = root.join("Game").join("one.mp4");
    write(&clip);
    let trashed = trash(&root, &clip).unwrap();
    // A leftover thumbnail at the name the restored clip will take.
    write(&thumbnail_path(&clip).unwrap());
    let back = restore(&root, &trashed).unwrap();
    assert_eq!(back, clip);
    assert!(!thumbnail_path(&back).unwrap().exists());
}

#[test]
fn a_replay_is_pictured_where_the_key_was_pressed() {
    let length = Duration::from_secs(30);
    let plain = ClipInfo::default();
    // About 3 s before the end, or the start of a very short clip.
    assert_eq!(thumbnail_at(length, &plain), Duration::from_secs(27));
    assert_eq!(thumbnail_at(Duration::from_secs(2), &plain), Duration::ZERO);
    // The last marker wins.
    let marked = ClipInfo {
        markers: vec![Duration::from_secs(20), Duration::from_secs(12)],
        ..ClipInfo::default()
    };
    assert_eq!(thumbnail_at(length, &marked), Duration::from_secs(20));
    // Long recordings and edits keep a third of the way in.
    let session = ClipInfo {
        session: true,
        ..marked.clone()
    };
    assert_eq!(thumbnail_at(length, &session), Duration::from_secs(10));
    let edit = ClipInfo {
        edited_from: Some("one.mp4".into()),
        ..marked
    };
    assert_eq!(thumbnail_at(length, &edit), Duration::from_secs(10));
}
