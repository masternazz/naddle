mod common;
use common::Rig;
use naddle_host::RecoveryJournal;
use naddle_ipc::ReplyCode;
use std::fs;

#[test]
fn recovery_moves_aside_only_incomplete_artifacts() {
    let rig = Rig::new("recover");
    let clips = rig.dir.join("clips");
    fs::create_dir_all(&clips).unwrap();
    let partial = clips.join("a.mp4.partial");
    let finished = clips.join("b.mp4");
    fs::write(&partial, b"half").unwrap();
    fs::write(&finished, b"whole").unwrap();
    let path = rig.dir.join("journal.json");
    let mut journal = RecoveryJournal::open(&path).unwrap();
    journal.begin(&partial).unwrap();
    // A finished clip that somehow reached the journal must still be left alone.
    journal.begin(&finished).unwrap();
    journal
        .begin(&clips.join("never-created.mp4.partial"))
        .unwrap();
    drop(journal); // the process dies here

    let mut journal = RecoveryJournal::open(&path).unwrap();
    let moved = journal.recover().unwrap();

    assert_eq!(moved, [clips.join("a.mp4.partial.incomplete")]);
    assert_eq!(rig.files(), ["a.mp4.partial.incomplete", "b.mp4"]);
    assert_eq!(fs::read(&finished).unwrap(), b"whole");
    assert!(
        RecoveryJournal::open(&path)
            .unwrap()
            .recover()
            .unwrap()
            .is_empty()
    );
}

#[test]
fn successful_save_leaves_nothing_to_recover() {
    let rig = Rig::new("complete");
    let mut host = rig.lifecycle();
    host.start();
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
    drop(host);
    let mut journal = RecoveryJournal::open(&rig.dir.join("journal.json")).unwrap();
    assert!(journal.recover().unwrap().is_empty());
    assert!(rig.files()[0].ends_with(".mp4"));
}

#[test]
fn failed_save_is_recovered_on_the_next_start() {
    let rig = Rig::new("failedsave");
    rig.capture.lock().unwrap().fail_save = true;
    let mut host = rig.lifecycle();
    host.start();
    assert_eq!(host.save_replay(30), ReplyCode::Rejected);
    drop(host);

    rig.lifecycle().start();
    assert!(rig.files()[0].ends_with(".incomplete"), "{:?}", rig.files());
}

#[test]
fn damaged_journal_is_set_aside_and_a_new_one_starts() {
    let rig = Rig::new("damaged");
    let path = rig.dir.join("journal.json");
    fs::write(&path, b"junk").unwrap();
    assert!(
        RecoveryJournal::open(&path)
            .unwrap()
            .recover()
            .unwrap()
            .is_empty()
    );
    assert_eq!(
        fs::read(rig.dir.join("journal.json.corrupt-1")).unwrap(),
        b"junk"
    );
}
