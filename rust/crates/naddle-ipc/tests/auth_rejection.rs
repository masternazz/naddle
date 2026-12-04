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

#[tokio::test(flavor = "multi_thread")]
async fn pipe_is_open_to_its_user_and_system_only() {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::Foundation::LocalFree;
    use windows_sys::Win32::Security::Authorization::{
        ConvertSecurityDescriptorToStringSecurityDescriptorW, GetSecurityInfo, SDDL_REVISION_1,
        SE_KERNEL_OBJECT,
    };
    use windows_sys::Win32::Security::{
        DACL_SECURITY_INFORMATION, OWNER_SECURITY_INFORMATION, PSECURITY_DESCRIPTOR,
    };

    let host = start("acl", Fake::default());
    let pipe = host.raw_pipe().await;
    let mut descriptor: PSECURITY_DESCRIPTOR = std::ptr::null_mut();
    let sddl = unsafe {
        let status = GetSecurityInfo(
            pipe.as_raw_handle(),
            SE_KERNEL_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            &mut descriptor,
        );
        assert_eq!(status, 0);
        let mut text: *mut u16 = std::ptr::null_mut();
        assert_ne!(
            ConvertSecurityDescriptorToStringSecurityDescriptorW(
                descriptor,
                SDDL_REVISION_1,
                OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                &mut text,
                std::ptr::null_mut(),
            ),
            0
        );
        let mut length = 0;
        while *text.add(length) != 0 {
            length += 1;
        }
        let sddl = String::from_utf16_lossy(std::slice::from_raw_parts(text, length));
        LocalFree(text.cast());
        LocalFree(descriptor);
        sddl
    };
    // The owner, then a protected list of exactly two entries: the same owner and SYSTEM. Windows may
    // print a well-known account as an alias (the CI runner's Administrator is "LA"), so the text is
    // compared whole, and the owner must not be a group or a shared account.
    let owner = sddl
        .strip_prefix("O:")
        .and_then(|rest| rest.split("D:").next())
        .unwrap_or_else(|| panic!("{sddl}"));
    assert_eq!(sddl, format!("O:{owner}D:P(A;;FA;;;{owner})(A;;FA;;;SY)"));
    assert!(
        !["WD", "BU", "AN", "AU", "BA", "SY"].contains(&owner),
        "{sddl}"
    );
}

#[tokio::test(flavor = "multi_thread")]
async fn silent_connection_is_dropped_within_a_second_or_so() {
    use tokio::io::AsyncReadExt;
    let host = start("silent", Fake::default());
    let mut pipe = host.raw_pipe().await;
    let began = std::time::Instant::now();
    let mut byte = [0u8; 1];
    // The server closes the pipe without a reply; the read ends with 0 bytes or an error.
    let _ = tokio::time::timeout(Duration::from_secs(4), pipe.read(&mut byte)).await;
    assert!(
        began.elapsed() < Duration::from_millis(2500),
        "{:?}",
        began.elapsed()
    );
}
