mod common;
use common::Rig;
use naddle_core::{AudioChannel, ChannelSource, FocusPrivacy, RecorderPhase};
use naddle_host::HostService;
use naddle_ipc::{AuthenticatedPipeServer, HostCommand, PipeClient, ReplyCode};
use std::sync::Arc;
use std::time::Duration;

#[tokio::test(flavor = "multi_thread")]
async fn studio_disconnect_does_not_stop_buffering() {
    let rig = Rig::new("studio");
    let mut lifecycle = rig.lifecycle();
    lifecycle.start();
    let service = Arc::new(HostService::new(lifecycle));
    let pipe = format!(r"\\.\pipe\naddle-host-test-{}", std::process::id());
    let server = AuthenticatedPipeServer::bind(&pipe, "t", service.clone()).unwrap();
    tokio::spawn(server.run());

    let studio = PipeClient::new(&pipe, "t", Duration::from_secs(2));
    studio.request(HostCommand::GetStatus).await.unwrap();
    drop(studio);

    assert_eq!(service.status_now().phase, RecorderPhase::Buffering);
    assert_eq!(rig.calls(), ["start paused=false"]);
}

#[test]
fn a_save_is_confirmed_once_it_is_frozen_before_its_file_is_written() {
    let rig = Rig::new("accepted");
    let service = HostService::new(rig.lifecycle());
    // Nothing to save before capture starts: no confirmation.
    let mut heard = 0;
    assert_eq!(service.save(30, || heard += 1), ReplyCode::Rejected);
    assert_eq!(heard, 0);
    service.lifecycle().start();
    let mut files_then = None;
    assert_eq!(
        service.save(30, || files_then = Some(rig.files())),
        ReplyCode::Ok
    );
    assert_eq!(files_then, Some(Vec::new()), "heard before the file exists");
    assert!(!rig.files().is_empty());
    // A write that fails was still accepted; the failure message says the rest.
    rig.capture.lock().unwrap().fail_save = true;
    assert_eq!(service.save(30, || heard += 1), ReplyCode::Rejected);
    assert_eq!(heard, 1);
}

#[test]
fn manual_pause_survives_a_restart_and_starts_paused() {
    let rig = Rig::new("pause");
    let mut host = rig.lifecycle();
    host.start();
    assert_eq!(host.set_paused(true), ReplyCode::Ok);
    rig.calls();

    rig.settings.0.lock().unwrap().defaults.frames_per_second = 30;
    assert_eq!(host.reload(1), ReplyCode::Ok);

    assert_eq!(rig.calls(), ["stop", "start paused=true"]);
    assert_eq!(host.status().phase, RecorderPhase::Paused);
}

#[test]
fn reload_restarts_only_when_capture_settings_change() {
    let rig = Rig::new("reload");
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();

    rig.settings.0.lock().unwrap().defaults.focus_privacy = FocusPrivacy::PauseCapture;
    assert_eq!(host.reload(1), ReplyCode::Ok);
    assert_eq!(
        rig.calls(),
        ["privacy PauseCapture"],
        "a policy change keeps the buffer"
    );
    assert_eq!(host.status().revision, 1);

    rig.settings.0.lock().unwrap().defaults.replay_seconds = 90;
    assert_eq!(host.reload(2), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["stop", "start paused=false"]);
}

fn channel(name: &str) -> AudioChannel {
    AudioChannel {
        name: name.into(),
        source: ChannelSource::Output(None),
        record: true,
        in_mix: true,
        volume_percent: 100,
        delay_ms: 0,
        voice: false,
    }
}

#[test]
fn channel_record_mix_volume_and_delay_change_without_a_restart() {
    let rig = Rig::new("channels");
    rig.settings.0.lock().unwrap().defaults.channels = vec![channel("Game"), channel("Chat")];
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();

    {
        let mut config = rig.settings.0.lock().unwrap();
        let chat = &mut config.defaults.channels[1];
        chat.record = false;
        chat.in_mix = false;
        chat.volume_percent = 40;
        chat.delay_ms = -120;
    }
    assert_eq!(host.reload(1), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["channels [true, false]"]);
    let status = host.status();
    assert_eq!(status.channels.len(), 2);

    // Adding, renaming or re-sourcing a channel does restart.
    rig.settings.0.lock().unwrap().defaults.channels[0].name = "Main".into();
    assert_eq!(host.reload(2), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["stop", "start paused=false"]);
    rig.settings.0.lock().unwrap().defaults.channels[0].source = ChannelSource::Input(None);
    assert_eq!(host.reload(3), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["stop", "start paused=false"]);
}

#[test]
fn too_many_or_repeated_channels_are_refused() {
    let rig = Rig::new("badchannels");
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();
    rig.settings.0.lock().unwrap().defaults.channels = vec![channel("A"), channel("A")];
    assert_eq!(host.reload(1), ReplyCode::Rejected);
    assert!(rig.calls().is_empty());
}

#[test]
fn unreadable_new_settings_keep_the_old_ones_running() {
    let rig = Rig::new("badreload");
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();
    rig.settings.0.lock().unwrap().defaults.frames_per_second = 0;
    assert_eq!(host.reload(1), ReplyCode::Rejected);
    assert!(rig.calls().is_empty());
    assert_eq!(host.status().revision, 0);
}

#[test]
fn failed_start_is_faulted_and_can_be_retried() {
    let rig = Rig::new("faulted");
    rig.capture.lock().unwrap().fail_start = true;
    let mut host = rig.lifecycle();
    host.start();
    let status = host.status();
    assert_eq!(status.phase, RecorderPhase::Faulted);
    assert_eq!(status.detail.as_deref(), Some("no device"));
    assert_eq!(host.save_replay(30), ReplyCode::Rejected);

    rig.capture.lock().unwrap().fail_start = false;
    assert_eq!(host.set_paused(false), ReplyCode::Ok);
    assert_eq!(host.status().phase, RecorderPhase::Buffering);
    assert_eq!(host.status().detail, None);
}

#[test]
fn dead_capture_is_restarted_by_the_next_tick() {
    let rig = Rig::new("died");
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();
    host.tick(None);
    assert!(rig.calls().is_empty());

    rig.capture.lock().unwrap().alive = false;
    host.tick(None);
    assert_eq!(rig.calls(), ["stop", "start paused=false"]);
    assert_eq!(host.status().phase, RecorderPhase::Buffering);
}

#[test]
fn save_works_while_buffering_or_paused_and_not_after_shutdown() {
    let rig = Rig::new("save");
    let mut host = rig.lifecycle();
    assert_eq!(host.save_replay(30), ReplyCode::Rejected);
    host.start();
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
    host.set_paused(true);
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
    assert_eq!(rig.files().len(), 2, "two saves never share a file name");
    host.shutdown();
    assert_eq!(host.status().phase, RecorderPhase::Idle);
    assert_eq!(host.save_replay(30), ReplyCode::Rejected);
}

#[test]
fn low_storage_pauses_in_any_mode_and_recovers_without_overriding_the_user() {
    let rig = Rig::new("storage");
    let reserve = rig.settings.0.lock().unwrap().defaults.reserve_bytes;
    let mut host = rig.lifecycle();
    host.tick(Some(reserve - 1));
    host.start();
    assert_eq!(rig.calls(), ["start paused=true"], "nothing is captured");
    assert_eq!(host.status().phase, RecorderPhase::StoragePaused);
    assert_eq!(host.status().storage.free_bytes, Some(reserve - 1));
    assert_eq!(host.save_replay(30), ReplyCode::Rejected);

    host.tick(Some(reserve));
    assert_eq!(rig.calls(), ["paused=false"]);
    assert_eq!(host.status().phase, RecorderPhase::Buffering);

    host.set_paused(true);
    host.tick(Some(0));
    host.tick(Some(reserve));
    assert_eq!(host.status().phase, RecorderPhase::Paused);
    assert_eq!(rig.calls(), ["paused=true"], "no unpause behind the user");
}

#[test]
fn the_host_answers_while_a_clip_is_being_written() {
    let rig = Rig::new("slowsave");
    rig.capture.lock().unwrap().save_delay = Duration::from_millis(800);
    let mut lifecycle = rig.lifecycle();
    lifecycle.start();
    let host = Arc::new(HostService::new(lifecycle));
    let saving = {
        let host = host.clone();
        std::thread::spawn(move || {
            host.perform(&naddle_core::HotkeyAction::SaveReplay { seconds: 30 })
        })
    };
    std::thread::sleep(Duration::from_millis(200));
    let asked = std::time::Instant::now();
    assert_eq!(host.status_now().phase, RecorderPhase::Buffering);
    assert!(
        asked.elapsed() < Duration::from_millis(300),
        "status was blocked"
    );
    assert_eq!(saving.join().unwrap(), ReplyCode::Ok);
}

#[test]
fn a_fixed_target_that_failed_is_retried_after_a_few_seconds() {
    let rig = Rig::new("retry");
    rig.capture.lock().unwrap().fail_start = true;
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();
    for _ in 0..9 {
        host.tick(None);
    }
    assert!(rig.calls().is_empty(), "not on every tick");
    rig.capture.lock().unwrap().fail_start = false;
    host.tick(None);
    assert_eq!(rig.calls(), ["start paused=false"]);
    assert_eq!(host.status().phase, RecorderPhase::Buffering);
}

#[test]
fn a_failed_capture_says_why_and_is_retried() {
    let rig = Rig::new("failure");
    let mut host = rig.lifecycle();
    host.start();
    rig.calls();
    {
        let mut capture = rig.capture.lock().unwrap();
        capture.alive = false;
        capture.failure = Some("the graphics device was lost".into());
    }
    host.tick(None);
    assert_eq!(rig.calls(), ["stop"]);
    let status = host.status();
    assert_eq!(status.phase, RecorderPhase::Faulted);
    assert!(status.detail.unwrap().contains("device was lost"));
    rig.capture.lock().unwrap().failure = None;
    for _ in 0..10 {
        host.tick(None);
    }
    assert_eq!(host.status().phase, RecorderPhase::Buffering);
}

#[test]
fn pause_can_be_toggled_off_again_whatever_the_phase() {
    let rig = Rig::new("toggle");
    rig.capture.lock().unwrap().fail_start = true;
    let mut host = rig.lifecycle();
    host.start();
    host.set_paused(true);
    let status = host.status();
    assert_eq!(status.phase, RecorderPhase::Faulted);
    assert!(status.paused, "so the next press resumes");
}
