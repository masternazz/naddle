// Release builds open no console window; the Host lives in the tray.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod self_test;

use naddle_host::{HostApp, HostPaths, RunHistory, WindowsCapture};
use naddle_windows::Shell;
use std::error::Error;
use std::future::Future;
use std::io::ErrorKind;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::PathBuf;
use std::process::ExitCode;

fn variable(name: &str) -> Result<PathBuf, String> {
    std::env::var_os(name)
        .map(PathBuf::from)
        .ok_or_else(|| format!("{name} is not set"))
}

/// Records until the user quits, and says why it ended.
async fn run(data: PathBuf, history: &RunHistory) -> Result<&'static str, Box<dyn Error>> {
    let paths = HostPaths {
        data,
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
    history.note(concat!("started, version ", env!("CARGO_PKG_VERSION")));
    println!("Naddle V3 Host is running (experimental). Quit from the tray icon.");
    if let Some(detail) = app.service().status_now().detail {
        println!("{detail}");
    }
    let notifier = shell.notifier();
    let outcome = app
        .run(
            events,
            move |view, balloon| notifier.show(view, balloon),
            move |chords, panel| notifier.set_hotkeys(chords, panel),
            play_save_sound,
        )
        .await;
    drop(shell);
    outcome
}

/// The person's own sound is the copy Studio keeps beside the settings.
fn play_save_sound(volume: u8, own: bool) {
    let file = own
        .then(|| naddle_ipc::data_dir().ok())
        .flatten()
        .map(|data| data.join(naddle_windows::OWN_SAVE_SOUND));
    naddle_windows::play_save_sound(volume, file.as_deref());
}

/// Runs the recorder. Nobody watches it, so whatever ends it is written down, and shown if the
/// user did not ask for it.
fn record() -> Result<(), Box<dyn Error>> {
    naddle_windows::detach_piped_output();
    let data = naddle_ipc::data_dir()?;
    let file = data.join("recorder.log");
    let history = RunHistory::new(file.clone());
    history.note_panics();
    let outcome = catch_unwind(AssertUnwindSafe(|| block_on(run(data, &history))))
        .unwrap_or_else(|_| Err("an internal error".into()));
    match outcome {
        Ok(why) => {
            history.note(&format!("ended: {why}"));
            Ok(())
        }
        Err(error) => {
            let second = error
                .downcast_ref::<std::io::Error>()
                .is_some_and(|error| error.kind() == ErrorKind::AddrInUse);
            if second {
                history.note("a second copy closed again, because the recorder is already running");
            } else {
                history.note(&format!("ended by an error: {error}"));
                naddle_windows::show_warning(&format!(
                    "The Naddle recorder has stopped, so no replay is being kept.\n\n\
                     Reason: {error}\n\nOpen Naddle V3 to start it again. Earlier starts and \
                     stops are listed in\n{}",
                    file.display()
                ));
            }
            Err(error)
        }
    }
}

fn block_on<T>(work: impl Future<Output = Result<T, Box<dyn Error>>>) -> Result<T, Box<dyn Error>> {
    tokio::runtime::Runtime::new()?.block_on(work)
}

fn main() -> ExitCode {
    let outcome = match std::env::args().nth(1).as_deref() {
        None => record(),
        Some("--self-test") => block_on(self_test::run()),
        Some(other) => Err(format!("unknown argument: {other}").into()),
    };
    match outcome {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("naddle-host: {error}");
            ExitCode::FAILURE
        }
    }
}
