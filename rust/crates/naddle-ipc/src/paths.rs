//! Where the Host and its clients meet for the current account.

use std::io;
use std::path::PathBuf;

fn variable(name: &str) -> io::Result<std::ffi::OsString> {
    std::env::var_os(name)
        .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, format!("{name} is not set")))
}

/// Settings, token and journal.
pub fn data_dir() -> io::Result<PathBuf> {
    Ok(PathBuf::from(variable("LOCALAPPDATA")?).join(r"Naddle\v3"))
}

/// Pipe names are machine wide, so each account gets its own.
pub fn user_pipe_name() -> io::Result<String> {
    let user = variable("USERNAME")?;
    Ok(format!(
        r"\\.\pipe\naddle-v3-host-{}",
        user.to_string_lossy()
    ))
}
