//! Voice clipping as its own program: the recorder starts `naddle-voice.exe`, talks to it in JSON
//! lines over stdin and stdout, and starts it again when it ends by itself.

use crate::app::VoiceController;
use naddle_core::addons::{VoiceLine, VoiceRequest, VoiceStart};
use naddle_core::{voice_listener_was_stable, voice_retry_delay};
use naddle_windows::VoiceEvent;
use std::io::{BufRead, BufReader, Read, Write};
use std::os::windows::process::CommandExt;
use std::path::Path;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

pub const NOT_INSTALLED: &str = "Voice clipping is not installed. Install it on the Add-ons page.";
pub const OTHER_VERSION: &str =
    "This Voice clipping is from another version of Naddle. Install it again on the Add-ons page.";

const CREATE_NO_WINDOW: u32 = 0x0800_0000;

/// `naddle-voice.exe --version`, or None when it does not run, prints nothing or takes over 2 s.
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

/// Changes whenever the file is installed, replaced or removed: its size and modified time.
pub fn program_stamp(program: &Path) -> Option<String> {
    let meta = std::fs::metadata(program).ok()?;
    Some(format!("{}-{:?}", meta.len(), meta.modified().ok()))
}

/// The add-on's process. Dropping it ends the process.
pub struct ChildVoice {
    child: Child,
    stdin: Mutex<ChildStdin>,
    ended: Arc<AtomicBool>,
}

impl ChildVoice {
    pub fn start(
        program: &Path,
        start: &VoiceStart,
        on_event: impl Fn(VoiceEvent) + Send + 'static,
    ) -> Result<Self, String> {
        let mut child = Command::new(program)
            .creation_flags(CREATE_NO_WINDOW)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|error| error.to_string())?;
        let (Some(mut stdin), Some(stdout)) = (child.stdin.take(), child.stdout.take()) else {
            let _ = child.kill();
            let _ = child.wait();
            return Err("no pipes".into());
        };
        let first = serde_json::to_string(start).map_err(|error| error.to_string())?;
        if let Err(error) = writeln!(stdin, "{first}").and_then(|()| stdin.flush()) {
            let _ = child.kill();
            let _ = child.wait();
            return Err(error.to_string());
        }
        let ended = Arc::new(AtomicBool::new(false));
        let flag = Arc::clone(&ended);
        let spawned = std::thread::Builder::new()
            .name("naddle-voice-reader".into())
            .spawn(move || {
                for line in BufReader::new(stdout).lines() {
                    let Ok(line) = line else { break };
                    if let Ok(line) = serde_json::from_str::<VoiceLine>(&line) {
                        on_event(VoiceEvent::from(line));
                    }
                }
                flag.store(true, Ordering::SeqCst);
            });
        if let Err(error) = spawned {
            let _ = child.kill();
            let _ = child.wait();
            return Err(error.to_string());
        }
        Ok(Self {
            child,
            stdin: Mutex::new(stdin),
            ended,
        })
    }
}

impl VoiceController for ChildVoice {
    fn cancel_naming(&self, id: u64) {
        let Ok(text) = serde_json::to_string(&VoiceRequest::CancelNaming { id }) else {
            return;
        };
        if let Ok(mut stdin) = self.stdin.lock() {
            let _ = writeln!(stdin, "{text}").and_then(|()| stdin.flush());
        }
    }

    fn ended(&self) -> bool {
        self.ended.load(Ordering::SeqCst)
    }
}

impl Drop for ChildVoice {
    fn drop(&mut self) {
        // The reader thread is not joined: it ends at the end of the pipe.
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

/// When to start the add-on again after it ended by itself.
#[derive(Default)]
pub struct Restarts {
    failures: u32,
    started: Option<Instant>,
    retry_at: Option<Instant>,
}

impl Restarts {
    pub fn started(&mut self, now: Instant) {
        self.started = Some(now);
        self.retry_at = None;
    }

    /// It ended without being asked to. Returns the wait before the next start.
    pub fn ended(&mut self, now: Instant) -> Duration {
        let ran = self
            .started
            .take()
            .map_or(Duration::ZERO, |at| now.saturating_duration_since(at));
        if voice_listener_was_stable(ran) {
            self.failures = 0;
        }
        let delay = voice_retry_delay(self.failures);
        self.failures += 1;
        self.retry_at = Some(now + delay);
        delay
    }

    pub fn may_start(&self, now: Instant) -> bool {
        self.retry_at.is_none_or(|at| now >= at)
    }

    pub fn reset(&mut self) {
        *self = Self::default();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use naddle_core::VoiceClipSettings;

    #[test]
    fn restarts_back_off_and_reset_after_a_stable_run() {
        let t0 = Instant::now();
        let mut r = Restarts::default();
        assert!(r.may_start(t0));
        r.started(t0);
        assert_eq!(r.ended(t0 + Duration::from_secs(1)), Duration::from_secs(5));
        assert!(!r.may_start(t0 + Duration::from_secs(5)));
        assert!(r.may_start(t0 + Duration::from_secs(6)));
        r.started(t0 + Duration::from_secs(6));
        assert_eq!(
            r.ended(t0 + Duration::from_secs(7)),
            Duration::from_secs(30)
        );
        r.started(t0 + Duration::from_secs(40));
        assert_eq!(
            r.ended(t0 + Duration::from_secs(41)),
            Duration::from_secs(60)
        );
        // A run of a minute or more counts as working: the next wait is the first one again.
        r.started(t0 + Duration::from_secs(200));
        assert_eq!(
            r.ended(t0 + Duration::from_secs(260)),
            Duration::from_secs(5)
        );
        r.reset();
        assert!(r.may_start(t0));
    }

    #[test]
    fn a_missing_program_has_no_stamp_or_version() {
        let missing = std::env::temp_dir().join("naddle-voice-missing-for-test.exe");
        assert_eq!(program_stamp(&missing), None);
        assert_eq!(program_version(&missing), None);
    }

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

    /// Needs `cargo build --workspace` first and speech on the machine.
    #[test]
    #[ignore]
    fn child_voice_round_trip() {
        let program = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../target/debug")
            .join(naddle_core::addons::VOICE_PROGRAM);
        let (tx, rx) = std::sync::mpsc::channel();
        let start = VoiceStart {
            settings: VoiceClipSettings::default(),
            microphone_device: None,
        };
        let mut voice = ChildVoice::start(&program, &start, move |event| {
            let _ = tx.send(event);
        })
        .expect("starts");
        let event = rx.recv_timeout(Duration::from_secs(10)).expect("an event");
        println!("first event: {event:?}");
        assert!(matches!(
            event,
            VoiceEvent::Listening { .. } | VoiceEvent::Error(_)
        ));
        let _ = voice.child.kill();
        let _ = voice.child.wait();
        assert!(voice.child.try_wait().unwrap().is_some());
        drop(voice);
    }
}
