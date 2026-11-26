mod common;
use common::scratch;
use naddle_core::{Catalog, CatalogError, ClipRecord, LocalStore, StoreError};
use std::fs;

fn clip(id: &str) -> ClipRecord {
    let path = format!(r"C:\Clips\Game\{id}.mp4").into();
    ClipRecord::new(id, path, "Game", 1_000, 30_000)
}

#[test]
fn edits_touch_only_the_named_clip() {
    let mut catalog = Catalog::default();
    catalog.add(clip("a")).unwrap();
    catalog.add(clip("b")).unwrap();
    assert_eq!(catalog.add(clip("a")), Err(CatalogError::DuplicateId));

    catalog.set_favorite("a", true).unwrap();
    catalog.set_tags("a", ["ace".to_string()]).unwrap();
    catalog.set_trashed("a", true).unwrap();
    assert!(catalog.get("a").unwrap().trashed);
    catalog.set_trashed("a", false).unwrap();

    let a = catalog.get("a").unwrap();
    assert!(a.favorite && !a.trashed && a.tags.contains("ace"));
    assert_eq!(catalog.get("b"), Some(&clip("b")));
    assert_eq!(
        catalog.set_favorite("missing", true),
        Err(CatalogError::NotFound)
    );
}

#[test]
fn corrupt_catalog_is_quarantined() {
    let path = scratch("catalog").join("catalog.json");
    fs::write(&path, b"\0\0").unwrap();
    assert!(matches!(
        LocalStore::load::<Catalog>(&path),
        Err(StoreError::Corrupt { .. })
    ));
    assert!(matches!(
        LocalStore::load::<Catalog>(&path),
        Err(StoreError::Io(_))
    ));
}
