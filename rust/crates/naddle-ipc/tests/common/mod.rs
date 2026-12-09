#![allow(dead_code)]
use naddle_core::{CaptureKind, ChannelStatus, HostStatus, RecorderPhase, StorageHealth};
use naddle_ipc::{AuthenticatedPipeServer, HostCommand, HostHandler, PipeClient, Reply, ReplyCode};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::windows::named_pipe::{ClientOptions, NamedPipeClient};

pub struct Fake {
    pub phase: RecorderPhase,
    pub delay: Duration,
    pub executed: Mutex<Vec<HostCommand>>,
}

impl Default for Fake {
    fn default() -> Self {
        Self {
            phase: RecorderPhase::Buffering,
            delay: Duration::ZERO,
            executed: Mutex::default(),
        }
    }
}

impl HostHandler for Fake {
    fn status(&self) -> HostStatus {
        HostStatus {
            paused: false,
            phase: self.phase,
            buffered_seconds: 0,
            capture_mode: CaptureKind::AutoGame,
            active_profile: None,
            storage: StorageHealth {
                free_bytes: None,
                reserve_bytes: 0,
            },
            channels: vec![ChannelStatus {
                name: "Microphone".into(),
                record: true,
                level_percent: 0,
            }],
            revision: 7,
            detail: None,
            unavailable_hotkeys: Vec::new(),
            recording_seconds: None,
            voice_clip_error: None,
            show_clip: None,
        }
    }

    fn execute(&self, command: &HostCommand) -> ReplyCode {
        std::thread::sleep(self.delay);
        self.executed.lock().unwrap().push(command.clone());
        ReplyCode::Ok
    }
}

pub struct Running {
    pub name: String,
    pub token: String,
    fake: Arc<Fake>,
}

pub fn start(label: &str, fake: Fake) -> Running {
    let name = format!(r"\\.\pipe\naddle-test-{label}-{}", std::process::id());
    let token = "test-token".to_string();
    let fake = Arc::new(fake);
    let server = AuthenticatedPipeServer::bind(&name, &token, fake.clone()).unwrap();
    tokio::spawn(server.run());
    Running { name, token, fake }
}

impl Running {
    pub fn client(&self) -> PipeClient {
        PipeClient::new(&self.name, &self.token, Duration::from_secs(2))
    }

    pub fn executed(&self) -> Vec<HostCommand> {
        self.fake.executed.lock().unwrap().clone()
    }

    pub async fn raw_pipe(&self) -> NamedPipeClient {
        loop {
            if let Ok(pipe) = ClientOptions::new().open(&self.name) {
                return pipe;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
    }

    pub async fn send_raw(&self, body: &[u8]) -> Reply {
        let mut pipe = self.raw_pipe().await;
        let length = u32::try_from(body.len()).unwrap();
        pipe.write_all(&length.to_le_bytes()).await.unwrap();
        pipe.write_all(body).await.unwrap();
        let mut length = [0; 4];
        pipe.read_exact(&mut length).await.unwrap();
        let mut reply = vec![0; u32::from_le_bytes(length) as usize];
        pipe.read_exact(&mut reply).await.unwrap();
        serde_json::from_slice(&reply).unwrap()
    }
}
