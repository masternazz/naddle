// Release builds open no console window; the Host lives in the tray.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod self_test;

use naddle_host::{HostApp, HostPaths, WindowsCapture};
use naddle_windows::Shell;
use std::error::Error;
use std::path::PathBuf;

fn variable(name: &str) -> Result<PathBuf, String> {
    std::env::var_os(name)
        .map(PathBuf::from)
        .ok_or_else(|| format!("{name} is not set"))
}

async fn run() -> Result<(), Box<dyn Error>> {
    let paths = HostPaths {
        data: naddle_ipc::data_dir()?,
        default_clip_root: variable("USERPROFILE")?.join(r"Videos\Naddle\clips"),
    };
    let replay_folder = paths.data.join("replay");
    let app = HostApp::new(
        paths,
        &naddle_ipc::user_pipe_name()?,
        Box::new(WindowsCapture::new(replay_folder)),
    )?;
    let (sender, events) = tokio::sync::mpsc::channel(16);
    let shell = Shell::start(move |event| {
        // A full queue means the Host is busy; dropping a repeat key press is harmless.
        let _ = sender.try_send(event);
    })?;
    println!("Naddle V3 Host is running (experimental). Quit from the tray icon.");
    if let Some(detail) = app.service().status_now().detail {
        println!("{detail}");
    }
    let notifier = shell.notifier();
    let outcome = app
        .run(
            events,
            move |tip, balloon| notifier.show(tip, balloon),
            move |chords| notifier.set_hotkeys(chords),
            naddle_windows::play_save_sound,
        )
        .await;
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
