//! Capability checks. They report metadata only and keep no frame or audio.

use naddle_windows::{CapabilityError, capture, media_foundation, wasapi};
use std::process::ExitCode;
use std::time::Duration;

const USAGE: &str = "usage: naddle-doctor capture [--probe-first-display]
       naddle-doctor audio --list
       naddle-doctor encoder";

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

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    let arguments: Vec<&str> = arguments.iter().map(String::as_str).collect();
    // Anything unrecognised prints usage and touches nothing.
    let outcome = match arguments[..] {
        ["capture"] => capture_report(false),
        ["capture", "--probe-first-display"] => capture_report(true),
        ["audio", "--list"] => audio_report(),
        ["encoder"] => encoder_report(),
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
