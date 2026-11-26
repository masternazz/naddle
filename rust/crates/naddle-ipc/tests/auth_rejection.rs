mod common;
use common::{Fake, start};
use naddle_ipc::{
    AuthenticatedPipeServer, HostCommand, PipeClient, ReplyCode, load_or_create_token,
};
use std::sync::Arc;
use std::time::Duration;

#[tokio::test(flavor = "multi_thread")]
async fn unauthenticated_client_cannot_save_replay() {
    let host = start("auth", Fake::default());
    let missing = br#"{"version":1,"command":{"SaveReplay":{"seconds":30}}}"#;
    let reply = host.send_raw(missing).await;
    assert_eq!(reply.code, ReplyCode::Unauthenticated);
    assert!(reply.status.is_none(), "no status without the token");

    let wrong = PipeClient::new(&host.name, "0000", Duration::from_secs(2));
    let reply = wrong
        .request(HostCommand::SaveReplay { seconds: 30 })
        .await
        .unwrap();
    assert_eq!(reply.code, ReplyCode::Unauthenticated);
    assert!(host.executed().is_empty());
}

#[tokio::test(flavor = "multi_thread")]
async fn a_second_server_cannot_take_over_the_pipe() {
    let host = start("squat", Fake::default());
    let second = AuthenticatedPipeServer::bind(&host.name, "x", Arc::new(Fake::default()));
    assert!(second.is_err());
}

#[test]
fn token_is_stable_random_and_private_to_its_owner() {
    let dir = std::env::temp_dir().join(format!("naddle-v3-token-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    let path = dir.join("host.token");
    let token = load_or_create_token(&path).unwrap();
    assert_eq!(token.len(), 64);
    assert_eq!(load_or_create_token(&path).unwrap(), token);
    assert_ne!(
        load_or_create_token(&dir.join("other.token")).unwrap(),
        token
    );

    let acl = std::process::Command::new("icacls")
        .arg(&path)
        .output()
        .unwrap();
    let acl = String::from_utf8_lossy(&acl.stdout);
    assert!(acl.contains("OWNER RIGHTS:(F)"), "{acl}");
    assert!(!acl.contains("(I)"), "no inherited entries: {acl}");
    assert_eq!(acl.matches(":(").count(), 2, "owner and SYSTEM only: {acl}");

    std::fs::write(&path, "short").unwrap();
    assert!(load_or_create_token(&path).is_err());
}
