//! Voice clipping, the add-on. The recorder starts it, gives it the settings on standard input and
//! reads what it hears from standard output. It ends when the recorder closes its standard input.
#![windows_subsystem = "windows"]

use naddle_core::addons::{VoiceLine, VoiceRequest, VoiceStart};
use naddle_windows::{VoiceClipper, VoiceListenerConfig};
use std::io::{BufRead, Write};
use std::process::ExitCode;
use std::sync::Mutex;

fn send(out: &Mutex<std::io::Stdout>, line: &VoiceLine) {
    let mut out = out.lock().unwrap_or_else(|e| e.into_inner());
    let written = serde_json::to_string(line)
        .map_err(std::io::Error::other)
        .and_then(|text| writeln!(out, "{text}"))
        .and_then(|()| out.flush());
    if written.is_err() {
        // The recorder is gone.
        std::process::exit(0);
    }
}

fn main() -> ExitCode {
    if std::env::args().nth(1).as_deref() == Some("--version") {
        let mut out = std::io::stdout();
        let _ = writeln!(out, "{}", env!("CARGO_PKG_VERSION"));
        let _ = out.flush();
        return ExitCode::SUCCESS;
    }
    let mut lines = std::io::stdin().lock().lines();
    let Some(Ok(first)) = lines.next() else {
        return ExitCode::FAILURE;
    };
    let Ok(start) = serde_json::from_str::<VoiceStart>(&first) else {
        return ExitCode::FAILURE;
    };
    let out: &'static Mutex<std::io::Stdout> = Box::leak(Box::new(Mutex::new(std::io::stdout())));
    let config = VoiceListenerConfig {
        settings: start.settings,
        microphone_device: start.microphone_device,
    };
    let clipper = match VoiceClipper::start(config, move |event| send(out, &VoiceLine::from(event)))
    {
        Ok(clipper) => clipper,
        Err(message) => {
            send(out, &VoiceLine::Error { message });
            return ExitCode::FAILURE;
        }
    };
    for line in lines.map_while(Result::ok) {
        if let Ok(VoiceRequest::CancelNaming { id }) = serde_json::from_str(&line) {
            clipper.cancel_naming(id);
        }
    }
    drop(clipper);
    ExitCode::SUCCESS
}
