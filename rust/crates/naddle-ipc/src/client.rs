use crate::auth::{current_user_sid, owner_sid_of};
use crate::frame::{read_frame, write_frame};
use crate::protocol::Request;
use crate::{HostCommand, PROTOCOL_VERSION, Reply};
use std::fmt;
use std::io;
use std::os::windows::io::AsRawHandle;
use std::time::Duration;
use tokio::net::windows::named_pipe::{ClientOptions, NamedPipeClient};

/// Windows `ERROR_PIPE_BUSY`: every instance is serving someone else for the moment.
const PIPE_BUSY: i32 = 231;

#[derive(Debug)]
pub enum ClientError {
    HostUnavailable,
    /// The Host did not answer in time. The command may still be carried out.
    Timeout,
    Io(io::Error),
}

impl fmt::Display for ClientError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::HostUnavailable => f.write_str("the recorder is not running"),
            Self::Timeout => f.write_str("the recorder did not answer in time"),
            Self::Io(error) => write!(f, "could not talk to the recorder: {error}"),
        }
    }
}

impl std::error::Error for ClientError {}

/// The token goes only to a pipe owned by this same account: a process of another user that
/// squatted the name first cannot receive it.
fn check_server_owner(pipe: NamedPipeClient) -> Result<NamedPipeClient, ClientError> {
    let owner = owner_sid_of(pipe.as_raw_handle()).map_err(ClientError::Io)?;
    if owner == current_user_sid().map_err(ClientError::Io)? {
        Ok(pipe)
    } else {
        Err(ClientError::Io(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "the pipe belongs to another account",
        )))
    }
}

pub struct PipeClient {
    name: String,
    token: String,
    timeout: Duration,
}

impl PipeClient {
    pub fn new(name: &str, token: &str, timeout: Duration) -> Self {
        Self {
            name: name.into(),
            token: token.into(),
            timeout,
        }
    }

    pub async fn request(&self, command: HostCommand) -> Result<Reply, ClientError> {
        tokio::time::timeout(self.timeout, self.exchange(command))
            .await
            .map_err(|_| ClientError::Timeout)?
    }

    async fn open(&self) -> Result<NamedPipeClient, ClientError> {
        loop {
            // The default security level lets the server identify, not impersonate, this client.
            match ClientOptions::new().open(&self.name) {
                Ok(pipe) => return check_server_owner(pipe),
                Err(error) if error.raw_os_error() == Some(PIPE_BUSY) => {
                    tokio::time::sleep(Duration::from_millis(10)).await;
                }
                Err(error) if error.kind() == io::ErrorKind::NotFound => {
                    return Err(ClientError::HostUnavailable);
                }
                Err(error) => return Err(ClientError::Io(error)),
            }
        }
    }

    async fn exchange(&self, command: HostCommand) -> Result<Reply, ClientError> {
        let mut pipe = self.open().await?;
        let request = Request {
            version: PROTOCOL_VERSION,
            token: self.token.clone(),
            command,
        };
        let body = serde_json::to_vec(&request).map_err(|e| ClientError::Io(e.into()))?;
        write_frame(&mut pipe, &body)
            .await
            .map_err(ClientError::Io)?;
        let reply = read_frame(&mut pipe).await.map_err(ClientError::Io)?;
        serde_json::from_slice(&reply).map_err(|e| ClientError::Io(e.into()))
    }
}
