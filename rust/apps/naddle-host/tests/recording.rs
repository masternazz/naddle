mod common;
use common::Rig;
use naddle_core::{HotkeyAction, RecorderPhase};
use naddle_host::{HostService, RecoveryJournal};
use naddle_ipc::ReplyCode;
use std::fs;

#[test]
fn a_session_is_written_as_partial_then_named_beside_the_clips() {
    let rig = Rig::new("session");
    let mut host = rig.lifecycle();
    host.start();
    assert_eq!(host.start_recording(), ReplyCode::Ok);
    assert_eq!(host.status().recording_seconds, Some(7));
    assert!(rig.files()[0].contains(" session "));
    assert!(rig.files()[0].ends_with(".mp4.partial"));
    assert_eq!(host.start_recording(), ReplyCode::Rejected);
    assert_eq!(host.stop_recording(), ReplyCode::Ok);
    assert_eq!(host.status().recording_seconds, None);
    let files = rig.files();
    assert!(
        files[0].contains(" session ") && files[0].ends_with(".mp4"),
        "{files:?}"
    );
    // Its markers are kept beside it.
    assert_eq!(files[1], format!("{}.json", files[0]));
    assert_eq!(files.len(), 2);
    let finished = host.take_finished_session().expect("the recording's path");
    assert!(finished.to_string_lossy().contains(" session "));
    assert_eq!(host.take_finished_session(), None);
    // Nothing is left for a crash recovery to find.
    drop(host);
    let mut journal = RecoveryJournal::open(&rig.dir.join("journal.json")).unwrap();
    assert!(journal.recover().unwrap().is_empty());
}

#[test]
fn starting_is_refused_with_a_reason_unless_capture_is_running() {
    let rig = Rig::new("refuse");
    let mut host = rig.lifecycle();
    assert_eq!(host.start_recording(), ReplyCode::Rejected);
    assert!(host.status().detail.unwrap().contains("not running"));
    host.start();
    host.set_paused(true);
    assert_eq!(host.start_recording(), ReplyCode::Rejected);
    assert!(host.status().detail.unwrap().contains("paused"));
    assert!(rig.files().is_empty());
}

#[test]
fn the_session_finishes_below_the_reserve_with_only_the_session_growing() {
    let rig = Rig::new("reserve");
    let mut host = rig.lifecycle();
    host.start();
    host.tick(Some(1 << 40));
    assert_eq!(host.start_recording(), ReplyCode::Ok);
    host.tick(Some(1 << 40));
    assert!(host.status().recording_seconds.is_some());
    host.tick(Some(1));
    let status = host.status();
    assert_eq!(status.recording_seconds, None);
    assert_eq!(status.phase, RecorderPhase::StoragePaused);
    assert!(rig.files()[0].ends_with(".mp4"), "{:?}", rig.files());
    assert!(host.take_finished_session().is_some());
}

#[test]
fn a_session_that_ends_by_itself_is_finished_with_what_was_written() {
    let rig = Rig::new("selfend");
    let mut host = rig.lifecycle();
    host.start();
    host.start_recording();
    {
        let mut capture = rig.capture.lock().unwrap();
        capture.session_over = true;
        capture.session_error = Some("the disk could not keep up".into());
    }
    host.tick(Some(1 << 40));
    assert_eq!(host.status().recording_seconds, None);
    assert!(
        host.status()
            .detail
            .unwrap()
            .contains("disk could not keep up")
    );
    assert!(rig.files()[0].ends_with(".mp4"));
}

#[test]
fn stopping_or_restarting_capture_finishes_the_session() {
    let rig = Rig::new("restart");
    let mut host = rig.lifecycle();
    host.start();
    host.start_recording();
    rig.settings.0.lock().unwrap().defaults.frames_per_second = 30;
    host.reload(1);
    assert_eq!(
        rig.calls().iter().filter(|c| *c == "session stop").count(),
        1
    );
    assert!(rig.files()[0].ends_with(".mp4"));
    assert_eq!(host.status().recording_seconds, None);
}

#[test]
fn the_hotkey_toggles_the_recording() {
    let rig = Rig::new("hotkey");
    let mut host = rig.lifecycle();
    host.start();
    let service = HostService::new(host);
    assert_eq!(
        service.perform(&HotkeyAction::ToggleRecording),
        ReplyCode::Ok
    );
    assert!(service.status_now().recording_seconds.is_some());
    assert_eq!(
        service.perform(&HotkeyAction::ToggleRecording),
        ReplyCode::Ok
    );
    assert!(service.status_now().recording_seconds.is_none());
}

#[test]
fn after_a_crash_only_an_empty_session_is_removed() {
    let rig = Rig::new("crash");
    let clips = rig.dir.join("clips");
    fs::create_dir_all(&clips).unwrap();
    let (junk, empty, clip) = (
        clips.join("a session 1.mp4.partial"),
        clips.join("a session 2.mp4.partial"),
        clips.join("a 3.mp4.partial"),
    );
    fs::write(&junk, b"not a video").unwrap();
    fs::write(&empty, b"").unwrap();
    fs::write(&clip, b"half").unwrap();
    let path = rig.dir.join("journal.json");
    let mut journal = RecoveryJournal::open(&path).unwrap();
    journal.begin_session(&junk).unwrap();
    journal.begin_session(&empty).unwrap();
    journal.begin(&clip).unwrap();
    drop(journal);
    let moved = RecoveryJournal::open(&path).unwrap().recover().unwrap();
    // A session without a readable picture is still kept: this PC may only lack the decoder.
    let (kept, clip) = ("a session 1.mp4", "a 3.mp4.partial.incomplete");
    assert_eq!(moved, [clips.join(kept), clips.join(clip)]);
    // The recording is kept with its info file, which says it is a recording.
    assert_eq!(rig.files(), [clip, kept, "a session 1.mp4.json"]);
}

#[test]
fn after_a_crash_a_real_session_file_becomes_a_playable_mp4_with_a_thumbnail() {
    use naddle_core::{AudioPlan, VideoCodec};
    use naddle_windows::{Recorder, RecorderOptions, SourceHandle};
    use std::time::Duration;
    let rig = Rig::new("crashreal");
    let clips = rig.dir.join("clips");
    fs::create_dir_all(&clips).unwrap();
    let Ok(recorder) = Recorder::start(RecorderOptions {
        source: SourceHandle::Synthetic(640, 360),
        frames_per_second: 30,
        bits_per_second: 2_000_000,
        codec: VideoCodec::H264,
        retention: Duration::from_secs(10),
        audio: AudioPlan::default(),
        synthetic_audio: true,
        voice: Default::default(),
        show_cursor: true,
        rate_control: Default::default(),
        keyframe_seconds: 2,
        adapter_vendor: None,
        force_cpu: true,
        output_height: None,
        start_paused: false,
        focus_privacy: None,
        replay_folder: None,
        memory_limit_bytes: u64::MAX,
        buffer_notice: None,
    }) else {
        return;
    };
    let live = clips.join("live.mp4");
    recorder.start_session(&live).unwrap();
    std::thread::sleep(Duration::from_secs(4));
    // What the disk holds if the Host is killed now.
    let partial = clips.join("g session 1.mp4.partial");
    fs::copy(&live, &partial).unwrap();
    drop(recorder);
    let path = rig.dir.join("journal.json");
    let mut journal = RecoveryJournal::open(&path).unwrap();
    journal.begin_session(&partial).unwrap();
    drop(journal);
    let moved = RecoveryJournal::open(&path).unwrap().recover().unwrap();
    assert_eq!(moved, [clips.join("g session 1.mp4")]);
    assert!(!partial.exists());
    assert!(naddle_core::thumbnail_path(&moved[0]).unwrap().is_file());
}

#[test]
fn each_request_to_show_a_clip_gets_a_new_id() {
    let rig = Rig::new("show");
    let mut host = rig.lifecycle();
    assert_eq!(host.status().show_clip, None);
    let clip = std::path::PathBuf::from(r"C:\c\Game\one.mp4");
    host.show_clip(Some(clip.clone()));
    let first = host.status().show_clip.unwrap();
    assert_eq!((first.id, first.path), (1, Some(clip)));
    // The same clip again is a new request; a clip that is gone asks for the Library alone.
    host.show_clip(None);
    let second = host.status().show_clip.unwrap();
    assert_eq!((second.id, second.path), (2, None));
}
