mod self_test;

use naddle_host::{CapturePort, CaptureStart, HostApp, HostPaths, default_hotkeys};
use naddle_windows::Shell;
use std::error::Error;
use std::path::{Path, PathBuf};

/// Honest stand-in until the Windows capture adapters exist.
struct NoCapture;

impl CapturePort for NoCapture {
    fn start(&mut self, _: &CaptureStart) -> Result<(), String> {
        Err("this V3 build cannot record yet; keep using V2".into())
    }

    fn stop(&mut self) {}
    fn set_paused(&mut self, _: bool) {}

    fn is_alive(&self) -> bool {
        false
    }

    fn save(&mut self, _: u32, _: &Path, _: &Path) -> Result<(), String> {
        Err("nothing is being captured".into())
    }

    fn add_marker(&mut self) -> Result<(), String> {
        Err("nothing is being captured".into())
    }
}

fn variable(name: &str) -> Result<PathBuf, String> {
    std::env::var_os(name)
        .map(PathBuf::from)
        .ok_or_else(|| format!("{name} is not set"))
}

async fn run() -> Result<(), Box<dyn Error>> {
    let paths = HostPaths {
        data: variable("LOCALAPPDATA")?.join(r"Naddle\v3"),
        default_clip_root: variable("USERPROFILE")?.join(r"Videos\Naddle\clips"),
    };
    // Pipe names are machine wide, so each account gets its own.
    let user = std::env::var("USERNAME")?;
    let app = HostApp::new(
        paths,
        &format!(r"\\.\pipe\naddle-v3-host-{user}"),
        Box::new(NoCapture),
    )?;
    let hotkeys = default_hotkeys().map(|(hotkey, _)| hotkey);
    let (sender, events) = tokio::sync::mpsc::channel(16);
    let shell = Shell::start(&hotkeys, move |event| {
        // A full queue means the Host is busy; dropping a repeat key press is harmless.
        let _ = sender.try_send(event);
    })?;
    for index in shell.unavailable_hotkeys() {
        eprintln!("hotkey {} is in use by another program", hotkeys[*index]);
    }
    println!("Naddle V3 Host is running. It does not record yet. Quit from the tray icon.");
    let outcome = app.run(events).await;
    drop(shell);
    outcome
}

#[tokio::main]
async fn main() -> std::process::ExitCode {
    let outcome = match std::env::args().nth(1).as_deref() {
        None => run().await,
        Some("--self-test") => self_test::run().await,
        Some(other) => Err(format!("unknown argument: {other}").into()),
    };
    match outcome {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("naddle-host: {error}");
            std::process::ExitCode::FAILURE
        }
    }
}
