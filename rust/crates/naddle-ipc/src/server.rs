use crate::auth::{Descriptor, current_user_sid, tokens_match};
use crate::frame::{read_frame, write_frame};
use crate::{HostCommand, PROTOCOL_VERSION, Reply, ReplyCode};
use naddle_core::HostStatus;
use std::io;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::net::windows::named_pipe::{NamedPipeServer, ServerOptions};
use tokio::sync::Semaphore;
use windows_sys::Win32::Security::SECURITY_ATTRIBUTES;

/// A client that has not finished sending within this is dropped.
const CLIENT_DEADLINE: Duration = Duration::from_secs(5);
const INSTANCE_RETRY: Duration = Duration::from_millis(500);
/// A client sends its login at once; one that stays silent this long only holds a slot.
const LOGIN_DEADLINE: Duration = Duration::from_secs(1);
const MAX_CLIENTS: usize = 16;
const MAX_REPLAY_SECONDS: u32 = 1_200;

/// Implemented by the Host. Calls arrive on blocking worker threads.
pub trait HostHandler: Send + Sync + 'static {
    fn status(&self) -> HostStatus;
    /// Carries out a command other than `GetStatus`.
    fn execute(&self, command: &HostCommand) -> ReplyCode;
}

struct Shared {
    token: String,
    handler: Arc<dyn HostHandler>,
    /// Makes the revision check and the reload one step.
    reload: Mutex<()>,
}

pub struct AuthenticatedPipeServer {
    name: String,
    first: NamedPipeServer,
    sddl: String,
    shared: Arc<Shared>,
}

fn instance(name: &str, first: bool, sddl: &str) -> io::Result<NamedPipeServer> {
    // Only the account that runs the Host (and SYSTEM) may open the pipe, so other accounts cannot
    // even read. `first` fails if another process already owns the name.
    let descriptor = Descriptor::from_sddl(sddl)?;
    let mut attributes = SECURITY_ATTRIBUTES {
        nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32,
        lpSecurityDescriptor: descriptor.as_ptr(),
        bInheritHandle: 0,
    };
    // SAFETY: `attributes` and the descriptor outlive the call, which copies them.
    unsafe {
        ServerOptions::new()
            .first_pipe_instance(first)
            .reject_remote_clients(true)
            .create_with_security_attributes_raw(name, (&raw mut attributes).cast())
    }
}

/// Owner and access list both name the real user SID, not `OW`: for an elevated Host the default
/// owner is Administrators, which a non-elevated Studio of the same user is not a member of.
fn pipe_sddl() -> io::Result<String> {
    let user = current_user_sid()?;
    Ok(format!("O:{user}D:P(A;;GA;;;{user})(A;;GA;;;SY)"))
}

impl AuthenticatedPipeServer {
    /// Claims the pipe name. Must be called inside a Tokio runtime.
    pub fn bind(name: &str, token: &str, handler: Arc<dyn HostHandler>) -> io::Result<Self> {
        let sddl = pipe_sddl()?;
        Ok(Self {
            name: name.into(),
            first: instance(name, true, &sddl)?,
            sddl,
            shared: Arc::new(Shared {
                token: token.into(),
                handler,
                reload: Mutex::new(()),
            }),
        })
    }

    /// Serves one request per connection.
    pub async fn run(self) -> io::Result<()> {
        let clients = Arc::new(Semaphore::new(MAX_CLIENTS));
        let mut waiting = self.first;
        loop {
            let permit = clients
                .clone()
                .acquire_owned()
                .await
                .map_err(io::Error::other)?;
            let connected = waiting.connect().await;
            // The next instance exists before this one is handled, so the name never lapses.
            // Windows may refuse one for a moment; that must not end the recorder.
            let next = loop {
                match instance(&self.name, false, &self.sddl) {
                    Ok(next) => break next,
                    Err(_) => tokio::time::sleep(INSTANCE_RETRY).await,
                }
            };
            let pipe = std::mem::replace(&mut waiting, next);
            if connected.is_ok() {
                let shared = self.shared.clone();
                tokio::spawn(async move {
                    // A failed client only loses its own connection.
                    let _ = serve(pipe, shared).await;
                    drop(permit);
                });
            }
        }
    }
}

async fn serve(mut pipe: NamedPipeServer, shared: Arc<Shared>) -> io::Result<()> {
    let reply = match tokio::time::timeout(LOGIN_DEADLINE, read_frame(&mut pipe)).await {
        Ok(Ok(body)) => tokio::task::spawn_blocking(move || answer(&shared, &body))
            .await
            .map_err(io::Error::other)?,
        Ok(Err(error)) if error.kind() == io::ErrorKind::InvalidData => {
            Reply::refused(ReplyCode::Malformed)
        }
        Ok(Err(error)) => return Err(error),
        Err(elapsed) => return Err(elapsed.into()),
    };
    let body = serde_json::to_vec(&reply)?;
    tokio::time::timeout(CLIENT_DEADLINE, async {
        write_frame(&mut pipe, &body).await?;
        // Wait for the client to close, so the reply is not discarded with the pipe.
        let _ = read_frame(&mut pipe).await;
        io::Result::Ok(())
    })
    .await?
}

/// Checks version, then token, and only then looks at the command.
fn answer(shared: &Shared, body: &[u8]) -> Reply {
    let Ok(mut request) = serde_json::from_slice::<serde_json::Value>(body) else {
        return Reply::refused(ReplyCode::Malformed);
    };
    if request["version"].as_u64() != Some(u64::from(PROTOCOL_VERSION)) {
        return Reply::refused(ReplyCode::UnsupportedVersion);
    }
    if !tokens_match(&shared.token, request["token"].as_str().unwrap_or_default()) {
        return Reply::refused(ReplyCode::Unauthenticated);
    }
    let Ok(command) = serde_json::from_value::<HostCommand>(request["command"].take()) else {
        return Reply::refused(ReplyCode::Malformed);
    };
    let code = match command {
        HostCommand::GetStatus => ReplyCode::Ok,
        HostCommand::SaveReplay { seconds } if !(1..=MAX_REPLAY_SECONDS).contains(&seconds) => {
            ReplyCode::Rejected
        }
        HostCommand::ReloadConfiguration { revision } => {
            let _serialised = shared.reload.lock().unwrap_or_else(|e| e.into_inner());
            if revision <= shared.handler.status().revision {
                ReplyCode::StaleRevision
            } else {
                shared.handler.execute(&command)
            }
        }
        _ => shared.handler.execute(&command),
    };
    if code != ReplyCode::Ok {
        return Reply::refused(code);
    }
    Reply {
        version: PROTOCOL_VERSION,
        code,
        status: Some(shared.handler.status()),
    }
}
