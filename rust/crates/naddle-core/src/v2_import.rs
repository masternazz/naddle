//! Reads a V2 `config.naddle` into V3 settings. The V2 file is only ever read.

use crate::config::is_drive_root;
use crate::{
    CaptureMode, Document, EncoderChoice, FocusPrivacy, GameProfile, Matcher, Overrides,
    RecorderSettings, V3Config,
};
use std::collections::HashMap;
use std::path::{Path, PathBuf};

/// The settings V3 would use, and what could not be carried over, for the user to read first.
#[derive(Clone, Debug)]
pub struct V2Import {
    pub config: V3Config,
    pub notes: Vec<String>,
}

type Fields<'a> = HashMap<&'a str, &'a str>;

/// Reads the string forms V2 writes: quoted, with `\\ \" \n \r \t \xHH` escapes.
fn unquote(value: &str) -> Option<String> {
    let mut chars = value.strip_prefix('"')?.strip_suffix('"')?.chars();
    let mut out = String::new();
    while let Some(c) = chars.next() {
        if c != '\\' {
            out.push(c);
            continue;
        }
        out.push(match chars.next()? {
            'n' => '\n',
            'r' => '\r',
            't' => '\t',
            'x' => {
                let hex: String = [chars.next()?, chars.next()?].iter().collect();
                char::from(u8::from_str_radix(&hex, 16).ok()?)
            }
            other => other,
        });
    }
    Some(out)
}

/// One V2 settings block (`settings.` or `profile.N.settings.`) laid over `base`.
fn settings(fields: &Fields, prefix: &str, base: &RecorderSettings) -> RecorderSettings {
    let get = |key: &str| fields.get(format!("{prefix}{key}").as_str()).copied();
    let number = |key: &str| get(key).and_then(|v| v.parse::<u64>().ok());
    let flag = |key: &str| get(key).map(|v| v == "true");
    let mut out = base.clone();
    if let Some(longest) = get("replay.clip_durations_seconds")
        .and_then(|v| v.split(',').filter_map(|n| n.parse::<u32>().ok()).max())
    {
        out.replay_seconds = longest.clamp(5, 1200);
    }
    if let Some(fps) = number("video.frames_per_second") {
        out.frames_per_second = fps.clamp(1, 240) as u32;
    }
    if let Some(bits) = number("video.bitrate_bits_per_second").filter(|b| *b >= 1_000_000) {
        out.bitrate_bits_per_second = u32::try_from(bits).unwrap_or(u32::MAX);
    }
    if let Some(encoder) = get("video.encoder") {
        out.encoder = if encoder == "cpu" {
            EncoderChoice::Cpu
        } else {
            EncoderChoice::PreferHardware
        };
    }
    out.focus_privacy = match get("focus_privacy_mode") {
        Some("pause_capture") => FocusPrivacy::PauseCapture,
        Some("continue_capture") => FocusPrivacy::Continue,
        Some(_) => FocusPrivacy::MaskVideoKeepMic,
        None => out.focus_privacy,
    };
    if let Some(bytes) = number("replay.minimum_free_space_bytes") {
        out.reserve_bytes = bytes;
    }
    out.microphone = flag("audio.microphone_track").unwrap_or(out.microphone);
    let computer = [
        "audio.game_track",
        "audio.remaining_system_track",
        "audio.compatibility_mix",
    ];
    if computer.iter().any(|key| get(key).is_some()) {
        out.system_audio = computer.iter().any(|key| flag(key) == Some(true));
    }
    if let Some(count) = number("excluded_executables.count") {
        out.excluded_executables = (0..count.min(256))
            .filter_map(|i| get(&format!("excluded_executables.{i}")).and_then(unquote))
            .collect();
    }
    // V2's music track: off is no Music track, and on with its program (V2 asks for one) is that
    // program. On without one keeps the default list.
    let program = get("audio.music_process")
        .and_then(unquote)
        .filter(|p| !p.trim().is_empty());
    match (flag("audio.music_track"), program) {
        (Some(false), _) => out.music_programs = Vec::new(),
        (Some(true), Some(program)) => {
            let name = Path::new(&program)
                .file_name()
                .map(|name| name.to_string_lossy().into_owned());
            out.music_programs = vec![name.unwrap_or(program)];
        }
        _ => {}
    }
    out
}

fn is_network_path(path: &std::path::Path) -> bool {
    use std::path::{Component, Prefix};
    matches!(
        path.components().next(),
        Some(Component::Prefix(p)) if !matches!(p.kind(), Prefix::Disk(_) | Prefix::VerbatimDisk(_))
    )
}

/// `default_clip_root` is used when V2 was saving to its own default folder.
pub fn import_v2(text: &str, default_clip_root: PathBuf) -> Result<V2Import, String> {
    let mut lines = text.lines();
    let version = lines
        .next()
        .and_then(|header| header.strip_prefix("NADDLE-CONFIG\t"))
        .and_then(|v| v.parse::<u32>().ok())
        .ok_or("this is not a Naddle V2 settings file")?;
    if !(1..=3).contains(&version) {
        return Err(format!("V2 settings format {version} is not supported"));
    }
    let fields: Fields = lines.filter_map(|line| line.split_once('=')).collect();
    if !fields.contains_key("settings.schema_version") {
        return Err("the V2 settings file is incomplete".into());
    }
    let text_of = |key: &str| fields.get(key).copied().and_then(unquote);

    let mut config = V3Config::new(default_clip_root);
    config.defaults = settings(&fields, "settings.", &config.defaults);
    let mut notes = Vec::new();
    if let Some(folder) = text_of("settings.replay.storage_directory").filter(|f| !f.is_empty()) {
        // The file is not trusted: it could point V3 at a share on another machine or at a
        // whole drive. Only a plain local folder is taken over.
        let folder = PathBuf::from(folder);
        if folder.is_absolute() && !is_network_path(&folder) && !is_drive_root(&folder) {
            config.clip_root = folder;
        } else {
            notes.push(format!(
                "V2 saved clips to {}, which V3 does not take over from a file. V3 keeps its default clip folder; choose another in Settings.",
                folder.display()
            ));
        }
    }
    config.defaults.capture = CaptureMode::AutoGame;
    if fields.get("settings.capture_mode") != Some(&"automatic_game") {
        notes.push("V2 recorded a chosen screen or window. V3 will use Auto Game.".into());
    }
    notes.push("Hotkeys stay Ctrl+Shift+F8, F9 and F10.".into());

    let count = fields
        .get("profiles.count")
        .and_then(|v| v.parse::<u32>().ok())
        .unwrap_or(0);
    for i in 0..count.min(128) {
        let prefix = format!("profile.{i}.");
        let name = text_of(&format!("{prefix}name"));
        let program = text_of(&format!("{prefix}executable"));
        let (Some(name), Some(program)) = (name, program) else {
            notes.push(format!("Profile {} could not be read.", i + 1));
            continue;
        };
        let matcher = match fields.get(format!("{prefix}match_kind").as_str()) {
            Some(&"exact_path") => Matcher::ExactPath(program.into()),
            _ => Matcher::FileName(program),
        };
        let theirs = settings(&fields, &format!("{prefix}settings."), &config.defaults);
        let base = &config.defaults;
        let differs = |a: u32, b: u32| (a != b).then_some(a);
        let overrides = Overrides {
            replay_seconds: differs(theirs.replay_seconds, base.replay_seconds),
            frames_per_second: differs(theirs.frames_per_second, base.frames_per_second),
            bitrate_bits_per_second: differs(
                theirs.bitrate_bits_per_second,
                base.bitrate_bits_per_second,
            ),
            microphone: (theirs.microphone != base.microphone).then_some(theirs.microphone),
            system_audio: (theirs.system_audio != base.system_audio).then_some(theirs.system_audio),
            output_height: None,
            hide_overlay: false,
        };
        config.profiles.push(GameProfile {
            name,
            matcher,
            overrides,
        });
    }
    config.validate()?;
    Ok(V2Import { config, notes })
}
