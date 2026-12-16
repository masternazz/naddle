//! Asking a program for its version without letting it hang the caller.

use std::io::Read;
use std::os::windows::process::CommandExt;
use std::path::Path;
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

const CREATE_NO_WINDOW: u32 = 0x0800_0000;

/// `program --version`, or None when it does not run, prints nothing or takes over 2 s.
pub fn program_version(program: &Path) -> Option<String> {
    run_for_output(program, &["--version"], Duration::from_secs(2))
}

fn run_for_output(program: &Path, args: &[&str], limit: Duration) -> Option<String> {
    let mut child = Command::new(program)
        .args(args)
        .creation_flags(CREATE_NO_WINDOW)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .ok()?;
    let started = Instant::now();
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) if started.elapsed() < limit => std::thread::sleep(Duration::from_millis(50)),
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
        }
    };
    // Its output is a version line, so it fits the pipe and is read after it exits.
    let mut text = String::new();
    child
        .stdout
        .take()?
        .take(1024)
        .read_to_string(&mut text)
        .ok()?;
    let text = text.trim().to_string();
    (status.success() && !text.is_empty()).then_some(text)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_program_that_never_exits_gives_no_version_in_time() {
        let began = Instant::now();
        let got = run_for_output(
            Path::new("cmd.exe"),
            &["/c", "ping", "-n", "10", "127.0.0.1"],
            Duration::from_secs(2),
        );
        assert_eq!(got, None);
        assert!(began.elapsed() < Duration::from_secs(4));
    }
}
