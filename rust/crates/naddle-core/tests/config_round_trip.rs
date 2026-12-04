mod common;
use common::{config, scratch};
use naddle_core::{LocalStore, Matcher, Overrides, StoreError, V3Config};
use std::fs;

#[test]
fn config_with_profiles_round_trips() {
    let path = scratch("roundtrip").join("config.json");
    LocalStore::save_atomic(&path, &config()).unwrap();
    assert_eq!(LocalStore::load::<V3Config>(&path).unwrap(), config());
}

#[test]
fn replacing_a_valid_document_keeps_it_as_the_backup() {
    let dir = scratch("backup");
    let path = dir.join("config.json");
    LocalStore::save_atomic(&path, &config()).unwrap();
    let mut changed = config();
    changed.defaults.replay_seconds = 90;
    LocalStore::save_atomic(&path, &changed).unwrap();
    let backup = LocalStore::load::<V3Config>(&dir.join("config.json.bak")).unwrap();
    assert_eq!(backup, config());
    assert_eq!(
        fs::read_dir(&dir).unwrap().count(),
        2,
        "no temporary file left"
    );
}

#[test]
fn corrupt_file_is_quarantined_not_deleted() {
    let path = scratch("corrupt").join("config.json");
    fs::write(&path, b"{ not json").unwrap();
    let Err(StoreError::Corrupt { quarantined, .. }) = LocalStore::load::<V3Config>(&path) else {
        panic!("expected a corrupt error");
    };
    assert!(!path.exists());
    assert_eq!(fs::read(quarantined).unwrap(), b"{ not json");
}

#[test]
fn newer_schema_is_left_untouched_by_load_and_save() {
    let path = scratch("newer").join("config.json");
    fs::write(&path, br#"{"schema_version":99}"#).unwrap();
    assert!(matches!(
        LocalStore::load::<V3Config>(&path),
        Err(StoreError::UnsupportedVersion(99))
    ));
    assert!(matches!(
        LocalStore::save_atomic(&path, &config()),
        Err(StoreError::UnsupportedVersion(99))
    ));
    assert_eq!(fs::read(&path).unwrap(), br#"{"schema_version":99}"#);
}

#[test]
fn invalid_documents_do_not_replace_the_file() {
    let path = scratch("invalid").join("config.json");
    LocalStore::save_atomic(&path, &config()).unwrap();

    let mut duplicate = config();
    let mut copy = duplicate.profiles[0].clone();
    copy.matcher = Matcher::FileName("Valorant.EXE".into());
    duplicate.profiles.push(copy);

    let mut bad_override = config();
    bad_override.profiles[0].overrides = Overrides {
        frames_per_second: Some(0),
        ..Overrides::default()
    };

    for invalid in [duplicate, bad_override] {
        assert!(matches!(
            LocalStore::save_atomic(&path, &invalid),
            Err(StoreError::Invalid(_))
        ));
    }
    assert_eq!(LocalStore::load::<V3Config>(&path).unwrap(), config());
}

#[test]
fn a_bare_drive_root_is_refused_but_a_network_share_is_not() {
    use naddle_core::Document;
    let check = |root: &str| V3Config::new(root.into()).validate();
    assert!(check(r"D:\").is_err());
    assert!(check(r"\\?\D:\").is_err());
    assert!(check(r"D:\Clips").is_ok());
    assert!(check(r"\\nas\clips").is_ok());
    assert!(check(r"\\nas\clips\2026").is_ok());
}
