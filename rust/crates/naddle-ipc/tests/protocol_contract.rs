mod common;
use common::{Fake, start};
use naddle_core::RecorderPhase;
use naddle_ipc::{ClientError, HostCommand, MAX_FRAME_BYTES, PipeClient, ReplyCode};
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};

#[tokio::test(flavor = "multi_thread")]
async fn every_command_reaches_the_host_and_returns_status() {
    let host = start("commands", Fake::default());
    for command in [
        HostCommand::GetStatus,
        HostCommand::SaveReplay { seconds: 30 },
        HostCommand::SetPaused { paused: true },
        HostCommand::AddMarker,
        HostCommand::StartRecording,
        HostCommand::StopRecording,
        HostCommand::ReloadConfiguration { revision: 8 },
    ] {
        let reply = host.client().request(command).await.unwrap();
        assert_eq!(reply.code, ReplyCode::Ok);
        assert_eq!(reply.status.unwrap().revision, 7);
    }
    assert_eq!(host.executed().len(), 6, "GetStatus executes nothing");
}

#[tokio::test(flavor = "multi_thread")]
async fn stale_revision_and_bad_replay_length_are_refused() {
    let host = start("refused", Fake::default());
    for (command, expected) in [
        (
            HostCommand::ReloadConfiguration { revision: 7 },
            ReplyCode::StaleRevision,
        ),
        (HostCommand::SaveReplay { seconds: 0 }, ReplyCode::Rejected),
        (
            HostCommand::SaveReplay { seconds: 1_201 },
            ReplyCode::Rejected,
        ),
    ] {
        assert_eq!(host.client().request(command).await.unwrap().code, expected);
    }
    assert!(host.executed().is_empty());
}

#[tokio::test(flavor = "multi_thread")]
async fn faulted_status_is_still_readable() {
    let host = start(
        "faulted",
        Fake {
            phase: RecorderPhase::Faulted,
            ..Fake::default()
        },
    );
    let reply = host.client().request(HostCommand::GetStatus).await.unwrap();
    assert_eq!(reply.status.unwrap().phase, RecorderPhase::Faulted);
}

#[tokio::test(flavor = "multi_thread")]
async fn bad_frames_get_a_terminal_reply_and_do_not_stop_the_host() {
    let host = start("frames", Fake::default());
    let wrong_version = format!(r#"{{"version":99,"token":"{}"}}"#, host.token);
    let wrong_command = format!(
        r#"{{"version":1,"token":"{}","command":"Format"}}"#,
        host.token
    );
    for (body, expected) in [
        ("not json".to_string(), ReplyCode::Malformed),
        (wrong_version, ReplyCode::UnsupportedVersion),
        (wrong_command, ReplyCode::Malformed),
    ] {
        assert_eq!(host.send_raw(body.as_bytes()).await.code, expected);
    }

    let mut pipe = host.raw_pipe().await;
    let oversized = u32::try_from(MAX_FRAME_BYTES + 1).unwrap();
    pipe.write_all(&oversized.to_le_bytes()).await.unwrap();
    let mut length = [0; 4];
    pipe.read_exact(&mut length).await.unwrap();
    let mut body = vec![0; u32::from_le_bytes(length) as usize];
    pipe.read_exact(&mut body).await.unwrap();
    assert!(String::from_utf8(body).unwrap().contains("Malformed"));

    let reply = host.client().request(HostCommand::GetStatus).await.unwrap();
    assert_eq!(reply.code, ReplyCode::Ok);
}

#[tokio::test(flavor = "multi_thread")]
async fn slow_host_times_out_and_absent_host_is_reported() {
    let host = start(
        "slow",
        Fake {
            delay: Duration::from_millis(600),
            ..Fake::default()
        },
    );
    let impatient = PipeClient::new(&host.name, &host.token, Duration::from_millis(100));
    assert!(matches!(
        impatient.request(HostCommand::AddMarker).await,
        Err(ClientError::Timeout)
    ));

    let nobody = PipeClient::new(r"\\.\pipe\naddle-test-nobody", "t", Duration::from_secs(1));
    assert!(matches!(
        nobody.request(HostCommand::GetStatus).await,
        Err(ClientError::HostUnavailable)
    ));
}
