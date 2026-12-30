//! Capability checks. They report metadata only and keep no frame or audio, except `record`
//! when asked to keep its file.

use naddle_core::{
    AudioPlan, AudioSource, BufferKind, BufferStorage, VideoCodec, VoiceSettings, plan_buffer,
};
use naddle_windows::{
    CapabilityError, Recorder, RecorderOptions, SourceHandle, capture, free_bytes,
    media_foundation, process_usage, system_facts, wasapi,
};
use std::path::PathBuf;
use std::process::ExitCode;
use std::time::Duration;

const USAGE: &str = "usage: naddle-doctor capture [--probe-first-display]
       naddle-doctor audio --list
       naddle-doctor audio --process <program.exe>
       naddle-doctor audio --playing
       naddle-doctor encoder
       naddle-doctor overlay <new file.png>
       naddle-doctor save-sound <new file.wav> [volume 0-100]
       naddle-doctor voice
       naddle-doctor bench <seconds> [--size WxH] [--fps N] [--height N] [--no-audio] [--channels N] [--voice] [--disk] [--hevc] [--hdr] [--session] [--cpu | --amd | --nvidia]
       naddle-doctor record [--cpu | --amd | --nvidia] --capture-screen-and-audio <seconds> [--keep <new file.mp4>]";

fn voice_report() -> Result<(), CapabilityError> {
    let recognizers = naddle_windows::speech::recognizers()?;
    if recognizers.is_empty() {
        println!("speech recognizers: none installed");
    } else {
        for name in recognizers {
            println!("speech recognizer: {name}");
        }
    }
    Ok(())
}

/// Writes the sound of a saved clip to a WAV file, without playing it.
fn save_sound(path: &str, volume: &str) -> Result<(), CapabilityError> {
    let volume = volume
        .parse::<u8>()
        .ok()
        .filter(|v| *v <= 100)
        .ok_or_else(|| CapabilityError("the volume must be 0 to 100".into()))?;
    let mut file = std::fs::File::create_new(path)?;
    std::io::Write::write_all(&mut file, &naddle_windows::save_sound_wav(volume))?;
    Ok(())
}

fn capture_report(probe: bool) -> Result<(), CapabilityError> {
    let displays = capture::displays()?;
    for display in &displays {
        let primary = if display.primary { ", primary" } else { "" };
        if display.name.is_empty() {
            println!(
                "{}: {}x{}{primary}",
                display.id, display.width, display.height
            );
        } else {
            println!(
                "{} ({}): {}x{}{primary}",
                display.id, display.name, display.width, display.height
            );
        }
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

/// The programs Windows lists with sound open, as Studio offers them. No stream is opened.
fn playing_report() -> Result<(), CapabilityError> {
    let programs = naddle_windows::playing_programs();
    for program in &programs {
        println!("playing: {program}");
    }
    println!(
        "{} programs with sound open; no audio stream was opened",
        programs.len()
    );
    Ok(())
}

/// Two channels (the default output and microphone) as usual; other counts are generated
/// outputs, up to the limit, for measuring many channels.
fn default_plan(channels: usize) -> AudioPlan {
    if channels == 2 {
        return AudioPlan::of(&[
            ("System", AudioSource::Output(None)),
            ("Microphone", AudioSource::Input(None)),
        ]);
    }
    let names: Vec<String> = (1..=channels).map(|n| format!("Channel {n}")).collect();
    let sources: Vec<_> = names
        .iter()
        .map(|name| (name.as_str(), AudioSource::Output(None)))
        .collect();
    AudioPlan::of(&sources)
}

/// Opens one running program's sound for two seconds and reports counts only; samples are
/// discarded.
fn process_audio_report(executable: &str) -> Result<(), CapabilityError> {
    if !naddle_windows::process_audio_supported() {
        println!("process audio is not supported on this Windows (needs build 20348)");
        return Ok(());
    }
    let report = naddle_windows::probe_process_audio(executable, Duration::from_secs(2))?;
    println!(
        "process {}: {} packets ({} frames, {} flagged silent)",
        report.process, report.packets, report.frames, report.silent_packets
    );
    println!(
        "timestamps usable: {} of {} packets",
        report.sane_timestamps, report.packets
    );
    println!(
        "audible signal: {}",
        if report.audible { "yes" } else { "no" }
    );
    println!("all samples were discarded");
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
        codec: VideoCodec::H264,
        // Longer runs keep the last two minutes, so memory use should level off.
        retention: Duration::from_secs(seconds.min(120)),
        audio: default_plan(2),
        start_paused: false,
        force_cpu: on == "--cpu",
        output_height: None,
        synthetic_audio: false,
        voice: Default::default(),
        show_cursor: true,
        rate_control: Default::default(),
        keyframe_seconds: 2,
        adapter_vendor: match on {
            "--amd" => Some(0x1002),
            "--nvidia" => Some(0x10de),
            _ => None,
        },
        focus_privacy: None,
        replay_folder: None,
        memory_limit_bytes: u64::MAX,
        buffer_notice: None,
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

/// Runs the real pipeline on a generated moving picture and tones: no capture, no audio device.
fn bench_report(arguments: &[&str]) -> Result<(), CapabilityError> {
    let bad = |text: &str| CapabilityError(text.into());
    let (mut seconds, mut size, mut fps, mut height) = (None, (1920, 1080), 60, None);
    let (mut cpu, mut vendor, mut channels) = (false, None, 2usize);
    let (mut disk, mut hevc, mut hdr, mut session, mut voice) = (false, false, false, false, false);
    let mut rest = arguments.iter();
    while let Some(&argument) = rest.next() {
        match argument {
            "--cpu" => cpu = true,
            "--no-audio" => channels = 0,
            "--channels" => {
                channels = rest
                    .next()
                    .and_then(|v| v.parse().ok())
                    .filter(|n| *n <= naddle_core::MAX_CHANNELS)
                    .ok_or_else(|| bad("--channels needs a number up to 8"))?;
            }
            "--disk" => disk = true,
            "--hevc" => hevc = true,
            "--hdr" => hdr = true,
            "--session" => session = true,
            "--voice" => voice = true,
            "--amd" => vendor = Some(0x1002),
            "--nvidia" => vendor = Some(0x10de),
            "--fps" => {
                fps = rest
                    .next()
                    .and_then(|v| v.parse().ok())
                    .ok_or_else(|| bad("--fps needs a number"))?;
            }
            "--height" => {
                height = Some(
                    rest.next()
                        .and_then(|v| v.parse().ok())
                        .ok_or_else(|| bad("--height needs a number"))?,
                );
            }
            "--size" => {
                size = rest
                    .next()
                    .and_then(|v| v.split_once('x'))
                    .and_then(|(w, h)| Some((w.parse().ok()?, h.parse().ok()?)))
                    .ok_or_else(|| bad("--size needs WxH"))?;
            }
            number => seconds = number.parse::<u64>().ok().filter(|s| (1..=120).contains(s)),
        }
    }
    let seconds = seconds.ok_or_else(|| bad("seconds must be 1 to 120"))?;
    if voice && channels == 0 {
        return Err(bad("--voice needs at least one channel"));
    }
    // One generated channel is marked as the microphone and gets the whole chain.
    let mut audio = default_plan(channels);
    if voice {
        audio.channels[0].voice = true;
    }
    let clean_up = if voice {
        VoiceSettings {
            noise_suppression: true,
            gate: true,
            gain_db: 6,
            ..VoiceSettings::default()
        }
    } else {
        VoiceSettings::default()
    };
    let bits_per_second = 20_000_000u32;
    let path = std::env::temp_dir().join(format!("naddle-bench-{}.mp4", std::process::id()));
    // The same choice the Host makes, with the setting forced.
    let estimate = u64::from(bits_per_second) * seconds / 8
        + ((channels + usize::from(channels > 1)) as u64 * 192_000 * seconds / 8);
    let memory = system_facts::installed_memory().unwrap_or(8 << 30);
    let buffer = plan_buffer(
        if disk {
            BufferStorage::Disk
        } else {
            BufferStorage::Memory
        },
        estimate,
        memory,
        free_bytes(&std::env::temp_dir()).unwrap_or(0),
    );
    let replay_folder = std::env::temp_dir().join("naddle-bench-replay");
    let before = process_usage();
    let started = std::time::Instant::now();
    let recorder = Recorder::start(RecorderOptions {
        source: if hdr {
            SourceHandle::SyntheticHdr(size.0, size.1)
        } else {
            SourceHandle::Synthetic(size.0, size.1)
        },
        frames_per_second: fps,
        bits_per_second,
        codec: if hevc {
            VideoCodec::Hevc
        } else {
            VideoCodec::H264
        },
        retention: Duration::from_secs(seconds),
        // Generated tones, never played, so memory includes audio.
        audio,
        synthetic_audio: true,
        voice: clean_up,
        show_cursor: true,
        rate_control: Default::default(),
        keyframe_seconds: 2,
        start_paused: false,
        force_cpu: cpu,
        output_height: height,
        adapter_vendor: vendor,
        focus_privacy: None,
        replay_folder: (buffer.kind == BufferKind::Disk).then_some(replay_folder.clone()),
        memory_limit_bytes: buffer.memory_limit_bytes,
        buffer_notice: buffer.notice.map(String::from),
    })?;
    let info = recorder.started.clone();
    // A session beside the replay for the whole run, from the same packets.
    let session_path =
        std::env::temp_dir().join(format!("naddle-bench-session-{}.mp4", std::process::id()));
    if session {
        recorder.start_session(&session_path)?;
    }
    std::thread::sleep(Duration::from_secs(seconds).saturating_sub(started.elapsed()));
    if let Some(failure) = recorder.failure() {
        return Err(CapabilityError(failure));
    }
    let stats = recorder.stats();
    let recorder_notice = recorder.audio_notice();
    let saved = recorder.save(Duration::from_secs(seconds), &path);
    let session_end = recorder.stop_session().map(|ending| ending.wait());
    drop(recorder);
    let usage = process_usage();
    let session_bytes = std::fs::metadata(&session_path).map_or(0, |file| file.len());
    let _ = std::fs::remove_file(&session_path);
    let file = std::fs::metadata(&path).map_or(0, |file| file.len());
    let _ = std::fs::remove_file(&path);
    saved?;
    println!("buffer: {:?}", buffer.kind);
    if voice {
        println!("voice: suppression, gate and +6 dB gain on channel 1");
    }
    if let Some(notice) = recorder_notice {
        println!("notice: {notice}");
    }
    println!("encoder: {} ({:?})", info.encoder, info.codec);
    if hdr {
        println!("source: synthetic HDR, tone mapped");
    }
    println!("adapter: {}", info.adapter);
    println!(
        "size: {}x{} at {} fps for {seconds} s",
        info.width, info.height, info.frames_per_second
    );
    println!(
        "frames encoded: {}, dropped: {}",
        stats.submitted, stats.dropped
    );
    println!("cpu seconds: {:.2}", usage.cpu_seconds - before.cpu_seconds);
    println!("peak private bytes: {}", usage.peak_private_bytes);
    println!("file bytes: {file}");
    if let Some(end) = session_end {
        println!(
            "session: {session_bytes} bytes, {} frames{}",
            end.frames,
            end.error
                .map_or(String::new(), |e| format!(", stopped early: {e}"))
        );
    }
    Ok(())
}

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    let mut arguments: Vec<&str> = arguments.iter().map(String::as_str).collect();
    if arguments.first() == Some(&"bench") {
        return match bench_report(&arguments[1..]) {
            Ok(()) => ExitCode::SUCCESS,
            Err(error) => {
                eprintln!("naddle-doctor: {error}");
                ExitCode::FAILURE
            }
        };
    }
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
        ["audio", "--playing"] => playing_report(),
        ["audio", "--process", executable] => process_audio_report(executable),
        ["encoder"] => encoder_report(),
        ["overlay", path] => naddle_windows::write_overlay_sheet(path.as_ref()),
        ["save-sound", path] => save_sound(path, "70"),
        ["save-sound", path, volume] => save_sound(path, volume),
        ["voice"] => voice_report(),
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
