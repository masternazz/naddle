//! Authenticated, versioned messages between the V3 Host and its clients over a named pipe.

mod auth;
mod client;
mod frame;
mod paths;
mod protocol;
mod server;

pub use auth::load_or_create_token;
pub use client::{ClientError, PipeClient};
pub use frame::MAX_FRAME_BYTES;
pub use paths::{data_dir, user_pipe_name};
pub use protocol::{HostCommand, PROTOCOL_VERSION, Reply, ReplyCode};
pub use server::{AuthenticatedPipeServer, HostHandler};
