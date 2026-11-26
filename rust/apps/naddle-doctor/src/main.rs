//! Capability checks. They report metadata only and keep no frame or audio, except `record`
//! when asked to keep its file.

use naddle_core::AudioRoute;
use naddle_windows::{
    CapabilityError, Recorder, RecorderOptions, capture, media_foundation, wasapi,
};
use std::path::PathBuf;
use std::process::ExitCode;
use std::time::Duration;

const USAGE: &str = "usage: naddle-doctor capture [--probe-first-display]
       naddle-doctor audio --list
       naddle-doctor encoder
       naddle-doctor record [--cpu | --amd | --nvidia] --capture-screen-and-audio <seconds> [--keep <new file.mp4>]";

fn capture_report(probe: bool) -> Result<(), CapabilityError> {
    let displays = capture::displays()?;
    for display in &displays {
        let primary = if display.primary { ", primary" } else { "" };
        println!(
            "{}: {}x{}{primary}",
            display.id, display.width, display.height
        );
    }
    println!(
        "capturable windows: {} (titles are not read)",
        capture::eligible_window_count()?
    );
    if probe {
        let first = displays
            .iter()
            .find(|display| display.primary)
            .or(displays.first())
            .ok_or_else(|| CapabilityError("no display to probe".into()))?;
        let frame = capture::probe_frame(first, Duration::from_secs(5))?;
        println!(
            "frame probe on {}: {}x{} received and discarded unread",
            first.id, frame.width, frame.height
        );
    }
    Ok(())
}

fn audio_report() -> Result<(), CapabilityError> {
    for endpoint in wasapi::endpoints()? {
        println!(
            "{:?}: {} ({} Hz, {} channels)",
            endpoint.direction, endpoint.name, endpoint.sample_rate, endpoint.channels
        );
    }
    println!("no audio stream was opened");
    Ok(())
}

fn encoder_report() -> Result<(), CapabilityError> {
    let encoders = media_foundation::h264_encoders()?;
    for encoder in &encoders {
        let kind = if encoder.hardware {
            "hardware"
        } else {
            "software"
        };
        println!("H.264 {kind}: {}", encoder.name);
    }
    println!(
        "{} reported by Windows; none test-encoded yet",
        encoders.len()
    );
    Ok(())
}

/// Records the primary display, the default output and the default microphone. The file is
/// deleted afterwards unless a path to keep it was given.
fn record_report(seconds: &str, keep: Option<&str>, on: &str) -> Result<(), CapabilityError> {
    let seconds: u64 = seconds
        .parse()
        .ok()
        .filter(|s| (1..=900).contains(s))
        .ok_or_else(|| CapabilityError("seconds must be 1 to 900".into()))?;
    let path = keep.map_or_else(
        || std::env::temp_dir().join(format!("naddle-doctor-{}.mp4", std::process::id())),
        PathBuf::from,
    );
    if path.exists() {
        return Err(CapabilityError("that file already exists".into()));
    }
    let displays = capture::displays()?;
    let display = displays
        .iter()
        .find(|display| display.primary)
        .or(displays.first())
        .ok_or_else(|| CapabilityError("no display to record".into()))?;
    let recorder = Recorder::start(RecorderOptions {
        source: display.source(),
        frames_per_second: 60,
        bits_per_second: 20_000_000,
        // Longer runs keep the last two minutes, so memory use should level off.
        retention: Duration::from_secs(seconds.min(120)),
        routes: vec![AudioRoute::System, AudioRoute::Microphone],
        start_paused: false,
        force_cpu: on == "--cpu",
        adapter_vendor: match on {
            "--amd" => Some(0x1002),
            "--nvidia" => Some(0x10de),
            _ => None,
        },
        focus_privacy: None,
    })?;
    let started = recorder.started.clone();
    println!(
        "recording {}x{} with {} for {seconds} s",
        started.width, started.height, started.encoder
    );
    for missing in &started.missing_audio {
        println!("audio not captured: {missing}");
    }
    std::thread::sleep(Duration::from_secs(seconds));
    if let Some(failure) = recorder.failure() {
        return Err(CapabilityError(failure));
    }
    let saved = recorder.save(Duration::from_secs(seconds.min(120)), &path);
    drop(recorder);
    let size = std::fs::metadata(&path).map_or(0, |file| file.len());
    if keep.is_none() {
        let _ = std::fs::remove_file(&path);
    }
    saved?;
    let fate = if keep.is_some() { "kept" } else { "deleted" };
    println!("clip written: {size} bytes, {fate}");
    Ok(())
}

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    let mut arguments: Vec<&str> = arguments.iter().map(String::as_str).collect();
    let on = match arguments[..] {
        ["record", choice @ ("--cpu" | "--amd" | "--nvidia"), ..] => {
            arguments.remove(1);
            choice
        }
        _ => "",
    };
    // Anything unrecognised prints usage and touches nothing.
    let outcome = match arguments[..] {
        ["capture"] => capture_report(false),
        ["capture", "--probe-first-display"] => capture_report(true),
        ["audio", "--list"] => audio_report(),
        ["encoder"] => encoder_report(),
        ["record", "--capture-screen-and-audio", seconds] => record_report(seconds, None, on),
        [
            "record",
            "--capture-screen-and-audio",
            seconds,
            "--keep",
            path,
        ] => record_report(seconds, Some(path), on),
        _ => {
            eprintln!("{USAGE}");
            return ExitCode::from(2);
        }
    };
    match outcome {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("naddle-doctor: {error}");
            ExitCode::FAILURE
        }
    }
}
