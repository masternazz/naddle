//! Everything the page can ask for. It has no other access to the computer.

use naddle_core::addons::VOICE_PROGRAM;
use naddle_core::{
    ChannelStatus, ClipFile, Favorites, LocalStore, QualityPreset, StoreError, V3Config,
    VoiceSettings, clip_inside, clip_key, import_v2, read_info, recommend, restore,
    sanitize_clip_label, scan, thumbnail_is_current, thumbnail_path, trash,
};
use naddle_ipc::{
    ClientError, HostCommand, PipeClient, Reply, ReplyCode, data_dir, load_or_create_token,
};
use naddle_windows::capture;
use serde::Serialize;
use std::io::ErrorKind;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;
use tauri::{AppHandle, Manager};

pub(crate) type Outcome<T> = Result<T, String>;

pub(crate) fn text(error: impl std::fmt::Display) -> String {
    error.to_string()
}

fn default_clip_root() -> Outcome<PathBuf> {
    let profile = std::env::var_os("USERPROFILE").ok_or("USERPROFILE is not set")?;
    Ok(PathBuf::from(profile).join(r"Videos\Naddle\clips"))
}

pub(crate) fn load_config() -> Outcome<V3Config> {
    match LocalStore::load(&data_dir().map_err(text)?.join("config.json")) {
        Ok(config) => Ok(config),
        Err(StoreError::Io(error)) if error.kind() == ErrorKind::NotFound => {
            Ok(V3Config::new(default_clip_root()?))
        }
        Err(error) => Err(text(error)),
    }
}

fn favorites_path() -> Outcome<PathBuf> {
    Ok(data_dir().map_err(text)?.join("favorites.json"))
}

fn load_favorites() -> Outcome<Favorites> {
    let path = favorites_path()?;
    match Favorites::load(&path) {
        Ok(favorites) => Ok(favorites),
        // A damaged list has been set aside; the clips themselves are unaffected. The list before
        // the last change is the best there is to show and to go on from.
        Err(StoreError::Io(error)) if error.kind() != ErrorKind::NotFound => Err(text(error)),
        Err(StoreError::Io(_) | StoreError::Corrupt { .. }) => {
            Ok(LocalStore::load(&path.with_file_name("favorites.json.bak")).unwrap_or_default())
        }
        Err(error) => Err(text(error)),
    }
}

async fn ask(command: HostCommand, timeout: Duration) -> Outcome<Reply> {
    let token =
        load_or_create_token(&data_dir().map_err(text)?.join("host.token")).map_err(text)?;
    let pipe = naddle_ipc::user_pipe_name().map_err(text)?;
    PipeClient::new(&pipe, &token, timeout)
        .request(command)
        .await
        .map_err(text)
}

/// Sends a command and turns a refusal into the recorder's own explanation.
async fn command(command: HostCommand, timeout: Duration, refused: &str) -> Outcome<()> {
    let reply = ask(command, timeout).await?;
    refusal_or_ok(reply, refused).await
}

async fn refusal_or_ok(reply: Reply, refused: &str) -> Outcome<()> {
    if reply.code == ReplyCode::Ok {
        return Ok(());
    }
    let detail = ask(HostCommand::GetStatus, Duration::from_secs(2))
        .await
        .ok()
        .and_then(|reply| reply.status)
        .and_then(|status| status.detail);
    Err(detail.unwrap_or_else(|| refused.into()))
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Snapshot {
    status: Option<naddle_core::HostStatus>,
    replay_seconds: u32,
    hotkeys: Vec<naddle_core::HotkeyBinding>,
}

/// Clips may be played from the clip folder and nowhere else. Called at startup and whenever the
/// folder changes, not on each poll.
pub fn allow_clip_folder(app: &AppHandle) -> Outcome<()> {
    let config = load_config()?;
    app.asset_protocol_scope()
        .allow_directory(&config.clip_root, true)
        .map_err(text)
}

#[tauri::command]
pub async fn get_status() -> Outcome<Snapshot> {
    let config = load_config()?;
    let status = ask(HostCommand::GetStatus, Duration::from_millis(600))
        .await
        .ok()
        .and_then(|reply| reply.status);
    let replay_seconds = status
        .as_ref()
        .and_then(|status| status.active_profile.as_ref())
        .and_then(|name| config.profiles.iter().find(|p| p.name == *name))
        .and_then(|profile| profile.overrides.replay_seconds)
        .unwrap_or(config.defaults.replay_seconds);
    Ok(Snapshot {
        status,
        replay_seconds,
        hotkeys: config.hotkeys,
    })
}

#[tauri::command]
pub fn start_recorder() -> Outcome<()> {
    // CREATE_NO_WINDOW: the recorder lives in the tray.
    const NO_WINDOW: u32 = 0x0800_0000;
    let recorder = std::env::current_exe()
        .map_err(text)?
        .with_file_name("naddle-host.exe");
    Command::new(&recorder)
        .creation_flags(NO_WINDOW)
        .spawn()
        .map(|_| ())
        .map_err(|error| format!("could not start {}: {error}", recorder.display()))
}

#[tauri::command]
pub async fn save_replay(seconds: u32) -> Outcome<()> {
    // Writing a clip takes about as long as the clip itself, so the wait grows with it.
    let wait = Duration::from_secs(30 + 2 * u64::from(seconds));
    match ask(HostCommand::SaveReplay { seconds }, wait).await {
        Ok(reply) => refusal_or_ok(reply, "there is nothing to save yet").await,
        // Still writing: the recorder reports "saving" in its status, and the clip is not lost.
        Err(error) if error == ClientError::Timeout.to_string() => Ok(()),
        Err(error) => Err(error),
    }
}

#[tauri::command]
pub async fn set_paused(paused: bool) -> Outcome<()> {
    command(
        HostCommand::SetPaused { paused },
        Duration::from_secs(15),
        "the recorder refused",
    )
    .await
}

#[tauri::command]
pub async fn start_recording() -> Outcome<()> {
    command(
        HostCommand::StartRecording,
        Duration::from_secs(15),
        "the recorder could not start a recording",
    )
    .await
}

#[tauri::command]
pub async fn stop_recording() -> Outcome<()> {
    // Finishing the file waits for the last of it to reach the disk.
    command(
        HostCommand::StopRecording,
        Duration::from_secs(60),
        "no recording is running",
    )
    .await
}

#[tauri::command]
pub fn get_settings() -> Outcome<V3Config> {
    load_config()
}

/// Drops blank entries and trims the rest.
fn tidy_lines(lines: &mut Vec<String>) {
    lines.retain(|line| !line.trim().is_empty());
    lines.iter_mut().for_each(|line| *line = line.trim().into());
}

#[tauri::command]
pub async fn save_settings(app: AppHandle, mut config: V3Config) -> Outcome<()> {
    // The text boxes give one entry per line, blank lines included.
    tidy_lines(&mut config.defaults.excluded_executables);
    tidy_lines(&mut config.defaults.voice_programs);
    tidy_lines(&mut config.defaults.music_programs);
    let path = data_dir().map_err(text)?.join("config.json");
    LocalStore::save_atomic(&path, &config).map_err(text)?;
    allow_clip_folder(&app)?;
    // A recorder that is not running reads the file when it starts.
    let Ok(reply) = ask(HostCommand::GetStatus, Duration::from_millis(600)).await else {
        return Ok(());
    };
    let revision = reply.status.map_or(1, |status| status.revision + 1);
    command(
        HostCommand::ReloadConfiguration { revision },
        Duration::from_secs(20),
        "saved, but the recorder did not apply the change",
    )
    .await
}

#[derive(Serialize)]
pub struct V2Found {
    config: V3Config,
    notes: Vec<String>,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V2State {
    found: Option<V2Found>,
    can_undo: bool,
}

/// V3 settings as they were before the first import.
fn before_import() -> Outcome<PathBuf> {
    Ok(data_dir()
        .map_err(text)?
        .join("config.before-v2-import.json"))
}

/// Reads V2's settings, if this PC has any. Nothing of V2's is ever written.
fn read_v2() -> Outcome<Option<V2Found>> {
    let clips = default_clip_root()?;
    let Some(videos) = clips.parent() else {
        return Ok(None);
    };
    let settings = match std::fs::read_to_string(videos.join("config.naddle")) {
        Ok(settings) => settings,
        Err(error) if error.kind() == ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(text(error)),
    };
    let imported = import_v2(&settings, clips.clone())?;
    Ok(Some(V2Found {
        config: imported.config,
        notes: imported.notes,
    }))
}

#[tauri::command]
pub fn v2_state() -> Outcome<V2State> {
    Ok(V2State {
        found: read_v2()?,
        can_undo: before_import()?.exists(),
    })
}

#[tauri::command]
pub async fn v2_import(app: AppHandle) -> Outcome<()> {
    let found = read_v2()?.ok_or("V2 settings were not found")?;
    let backup = before_import()?;
    if !backup.exists() {
        LocalStore::save_atomic(&backup, &load_config()?).map_err(text)?;
    }
    let mut config = found.config;
    // The person has already been through the first start; an import must not show the card again.
    config.welcome_pending = false;
    save_settings(app, config).await
}

#[tauri::command]
pub async fn v2_undo(app: AppHandle) -> Outcome<()> {
    let backup = before_import()?;
    let earlier: V3Config = LocalStore::load(&backup).map_err(text)?;
    save_settings(app, earlier).await?;
    std::fs::remove_file(backup).map_err(text)
}

#[derive(Serialize)]
pub struct Display {
    id: String,
    width: u32,
    height: u32,
    primary: bool,
}

#[tauri::command]
pub fn list_displays() -> Outcome<Vec<Display>> {
    Ok(capture::displays()
        .map_err(text)?
        .into_iter()
        .map(|d| Display {
            id: d.id,
            width: d.width,
            height: d.height,
            primary: d.primary,
        })
        .collect())
}

#[derive(Serialize)]
pub struct AudioDevice {
    id: String,
    name: String,
    input: bool,
    default: bool,
}

#[tauri::command]
pub fn list_audio_devices() -> Outcome<Vec<AudioDevice>> {
    Ok(naddle_windows::wasapi::endpoints()
        .map_err(text)?
        .into_iter()
        .map(|e| AudioDevice {
            id: e.id,
            name: e.name,
            input: e.direction == naddle_windows::wasapi::Direction::Input,
            default: e.is_default,
        })
        .collect())
}

/// The programs Windows lists with sound open now, as its volume mixer does, by file name.
#[tauri::command]
pub async fn playing_programs() -> Vec<String> {
    // Asking Windows can be slow, so it stays off the main thread.
    tauri::async_runtime::spawn_blocking(naddle_windows::playing_programs)
        .await
        .unwrap_or_default()
}

/// Programs with a window open, for picking a game. Empty if Windows cannot be asked.
#[tauri::command]
pub async fn running_programs() -> Vec<String> {
    tauri::async_runtime::spawn_blocking(naddle_windows::running_programs)
        .await
        .unwrap_or_default()
}

/// The folder the person picks, or None when they cancel. The picker sits over Studio's window.
#[tauri::command]
pub async fn pick_folder(window: tauri::WebviewWindow, start: String) -> Option<String> {
    let owner = window.hwnd().map(|handle| handle.0 as isize).unwrap_or(0);
    tauri::async_runtime::spawn_blocking(move || {
        naddle_windows::pick_folder(owner, Path::new(&start))
    })
    .await
    .ok()
    .flatten()
    .map(|path| path.display().to_string())
}

#[tauri::command]
pub fn recommended_quality() -> Outcome<QualityPreset> {
    let facts = naddle_windows::system_facts::read().map_err(text)?;
    Ok(recommend(&facts))
}

#[tauri::command]
pub fn list_clips() -> Outcome<Vec<ClipFile>> {
    scan(&load_config()?.clip_root, &load_favorites()?).map_err(text)
}

pub(crate) fn checked(path: &Path) -> Outcome<(PathBuf, PathBuf)> {
    let root = load_config()?.clip_root;
    let clip = clip_inside(&root, path).map_err(text)?;
    Ok((root, clip))
}

#[tauri::command]
pub fn set_favorite(path: PathBuf, favorite: bool) -> Outcome<()> {
    let (_, clip) = checked(&path)?;
    let mut favorites = load_favorites()?;
    if favorite {
        favorites.clips.insert(clip_key(&clip));
    } else {
        favorites.clips.remove(&clip_key(&clip));
    }
    favorites.save(&favorites_path()?).map_err(text)
}

#[tauri::command]
pub fn trash_clip(path: PathBuf) -> Outcome<()> {
    let (root, clip) = checked(&path)?;
    trash(&root, &clip).map(|_| ()).map_err(text)
}

#[tauri::command]
pub fn restore_clip(path: PathBuf) -> Outcome<()> {
    let (root, clip) = checked(&path)?;
    restore(&root, &clip).map(|_| ()).map_err(text)
}

/// The longest name Studio gives a clip, in characters.
const NAME_CHARS: usize = 100;

/// Gives a clip a new name in its folder and returns its new path. Path characters are dropped and
/// reserved names changed, as for spoken names; a name another clip has gets a number. Its
/// thumbnail, info file and favorite follow it.
#[tauri::command]
pub fn rename_clip(path: PathBuf, name: String) -> Outcome<PathBuf> {
    let (_, clip) = checked(&path)?;
    let stem = sanitize_clip_label(&name, NAME_CHARS).ok_or("Type a name.")?;
    let renamed = naddle_core::rename_clip(&clip, &stem).map_err(text)?;
    let mut favorites = load_favorites()?;
    if favorites.moved(&clip, &renamed) {
        favorites.save(&favorites_path()?).map_err(text)?;
    }
    Ok(renamed)
}

/// The clip's thumbnail, made now if it is missing or older than the clip.
#[tauri::command]
pub async fn thumbnail(path: PathBuf) -> Outcome<PathBuf> {
    let (_, clip) = checked(&path)?;
    if thumbnail_is_current(&clip) {
        return thumbnail_path(&clip).ok_or_else(|| "the clip has no name".into());
    }
    tauri::async_runtime::spawn_blocking(move || {
        naddle_windows::write_thumbnail(&clip).map_err(text)
    })
    .await
    .map_err(text)?
}

/// Marker times in seconds from the start of the clip.
#[tauri::command]
pub fn clip_markers(path: PathBuf) -> Outcome<Vec<f64>> {
    let (_, clip) = checked(&path)?;
    Ok(read_info(&clip)
        .markers
        .iter()
        .map(Duration::as_secs_f64)
        .collect())
}

#[tauri::command]
pub fn copy_clip(path: PathBuf) -> Outcome<()> {
    let (_, clip) = checked(&path)?;
    naddle_windows::copy_files(&[clip]).map_err(text)
}

#[tauri::command]
pub fn reveal_clip(path: PathBuf) -> Outcome<()> {
    let (_, clip) = checked(&path)?;
    // Explorer wants the switch and the quoted path as one raw argument.
    Command::new(naddle_windows::windows_dir().join("explorer.exe"))
        .raw_arg(format!("/select,\"{}\"", clip.display()))
        .spawn()
        .map(|_| ())
        .map_err(text)
}

/// The clip `--clip` asked for, until the window takes it.
pub struct StartClip(pub std::sync::Mutex<Option<PathBuf>>);

/// The clip Studio was started to show, once; only a clip in the clip folder.
#[tauri::command]
pub fn start_clip(asked: tauri::State<'_, StartClip>) -> Option<PathBuf> {
    let clip = asked.0.lock().ok()?.take()?;
    checked(&clip).ok().map(|(_, clip)| clip)
}

/// The channel meters, polled often. It only asks the Host for its status: no settings are read
/// or written, and a Host that is not running (or slow) gives an empty list.
#[tauri::command]
pub async fn channel_levels() -> Outcome<Vec<ChannelStatus>> {
    let status = ask(HostCommand::GetStatus, Duration::from_millis(300))
        .await
        .ok()
        .and_then(|reply| reply.status);
    Ok(status.map(|status| status.channels).unwrap_or_default())
}

/// Listens to the microphone for 3 seconds and gives the level (dB) the gate should open at.
/// The sound stays in memory and is dropped.
#[tauri::command]
pub async fn measure_noise(device: Option<String>, voice: VoiceSettings) -> Result<i8, String> {
    voice.validate()?;
    tauri::async_runtime::spawn_blocking(move || {
        naddle_windows::measure_noise(device.as_deref(), &voice).map_err(text)
    })
    .await
    .map_err(text)?
}

fn own_save_sound() -> Outcome<PathBuf> {
    Ok(data_dir()
        .map_err(text)?
        .join(naddle_windows::OWN_SAVE_SOUND))
}

/// Plays the sound of a saved clip, the person's own or the built-in one, so it can be tried. It
/// returns at once.
#[tauri::command]
pub fn play_save_sound(volume_percent: u8, own: bool) -> Outcome<()> {
    let file = if own { Some(own_save_sound()?) } else { None };
    naddle_windows::play_save_sound(volume_percent.min(100), file.as_deref());
    Ok(())
}

/// Checks a WAV file the person chose and keeps a copy beside the settings, so moving or deleting
/// the original changes nothing. The page reads the file; its path never comes here.
#[tauri::command]
pub fn choose_save_sound(bytes: Vec<u8>) -> Outcome<()> {
    let kept = naddle_windows::own_save_sound(&bytes)?;
    let path = own_save_sound()?;
    if let Some(folder) = path.parent() {
        std::fs::create_dir_all(folder).map_err(text)?;
    }
    let partial = path.with_extension("wav.partial");
    std::fs::write(&partial, kept).map_err(text)?;
    std::fs::rename(&partial, &path).map_err(text)
}

#[tauri::command]
pub fn get_autostart() -> Result<bool, String> {
    Ok(naddle_windows::starts_with_windows())
}

#[tauri::command]
pub fn set_autostart(on: bool) -> Result<(), String> {
    let host = std::env::current_exe()
        .map_err(text)?
        .with_file_name("naddle-host.exe");
    naddle_windows::set_starts_with_windows(&host, on).map_err(text)
}

/// Compared with the releases on GitHub, and sent as `User-Agent: Naddle/<version>`.
const VERSION: &str = env!("CARGO_PKG_VERSION");

#[derive(Serialize)]
pub struct UpdateInfo {
    version: String,
    /// GitHub's release notes. The page shows them as plain text.
    notes: String,
}

#[tauri::command]
pub fn app_version() -> &'static str {
    VERSION
}

/// Asks GitHub for a newer Naddle. Only the Check for updates button calls this.
#[tauri::command]
pub async fn check_update(test_versions: bool) -> Outcome<Option<UpdateInfo>> {
    tauri::async_runtime::spawn_blocking(move || {
        let found = naddle_windows::update::find_update(VERSION, test_versions);
        Ok(found.map_err(text)?.map(|release| UpdateInfo {
            version: release.version_text().into(),
            notes: release.notes().into(),
        }))
    })
    .await
    .map_err(text)?
}

#[derive(Serialize)]
pub struct AddonInfo {
    installed: bool,
    version: Option<String>,
    /// The add-on is the version of this Naddle.
    current: bool,
}

#[derive(Serialize)]
pub struct AddonsInfo {
    voice: AddonInfo,
}

/// Where an add-on lives: beside Studio. Only Voice clipping exists.
fn addon_path(name: &str) -> Outcome<PathBuf> {
    match name {
        "voice" => Ok(std::env::current_exe()
            .map_err(text)?
            .with_file_name(VOICE_PROGRAM)),
        _ => Err("Unknown add-on.".into()),
    }
}

/// `program --version`, or None when it does not run, prints nothing or takes over 2 s.
fn program_version(program: &Path) -> Option<String> {
    use std::io::Read;
    use std::process::Stdio;
    use std::time::Instant;
    let mut child = Command::new(program)
        .arg("--version")
        .creation_flags(0x0800_0000)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .ok()?;
    let started = Instant::now();
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) if started.elapsed() < Duration::from_secs(2) => {
                std::thread::sleep(Duration::from_millis(50));
            }
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
        }
    };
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

/// What is installed beside Studio. Reads files and runs the add-on; never uses the network.
#[tauri::command]
pub async fn addons() -> AddonsInfo {
    tauri::async_runtime::spawn_blocking(|| {
        let voice = addon_path("voice").ok().filter(|path| path.exists());
        let version = voice.as_deref().and_then(program_version);
        AddonsInfo {
            voice: AddonInfo {
                installed: voice.is_some(),
                current: version.as_deref() == Some(VERSION),
                version,
            },
        }
    })
    .await
    .unwrap_or(AddonsInfo {
        voice: AddonInfo {
            installed: false,
            version: None,
            current: false,
        },
    })
}

/// Downloads and checks the add-on of this version and puts it beside Studio. The page turns it on.
#[tauri::command]
pub async fn install_addon(name: String, on_progress: tauri::ipc::Channel<f32>) -> Outcome<()> {
    let path = addon_path(&name)?;
    tauri::async_runtime::spawn_blocking(move || {
        let last = std::cell::Cell::new(-1.0f32);
        let download = naddle_windows::update::download_addon(VERSION, VOICE_PROGRAM, &|done| {
            if done >= 1.0 || done - last.get() >= 0.01 {
                last.set(done);
                let _ = on_progress.send(done);
            }
        })
        .map_err(text)?;
        let staged = path.with_extension("exe.new");
        let placed = std::fs::copy(&download, &staged)
            .and_then(|_| std::fs::rename(&staged, &path))
            .map_err(|error| {
                let _ = std::fs::remove_file(&staged);
                format!("The add-on could not be put in place: {error}")
            });
        if let Some(folder) = download.parent() {
            let _ = std::fs::remove_dir_all(folder);
        }
        placed
    })
    .await
    .map_err(text)?
}

/// Deletes the add-on. It may take a moment to let go of its file after it is told to stop.
#[tauri::command]
pub async fn remove_addon(name: String) -> Outcome<()> {
    let path = addon_path(&name)?;
    tauri::async_runtime::spawn_blocking(move || {
        for attempt in 0..20 {
            match std::fs::remove_file(&path) {
                Ok(()) => return Ok(()),
                Err(error) if error.kind() == ErrorKind::NotFound => return Ok(()),
                Err(_) if attempt < 19 => std::thread::sleep(Duration::from_millis(250)),
                Err(_) => {}
            }
        }
        Err("Voice clipping is still running. Try Remove again in a moment.".into())
    })
    .await
    .map_err(text)?
}

/// Downloads and checks the setup of `version`, starts it and closes Studio. The setup closes the
/// recorder and opens Naddle again when it is done. Progress goes from 0 to 1.
#[tauri::command]
pub async fn install_update(
    app: AppHandle,
    version: String,
    on_progress: tauri::ipc::Channel<f32>,
) -> Outcome<()> {
    let setup = tauri::async_runtime::spawn_blocking(move || {
        let last = std::cell::Cell::new(-1.0f32);
        // An installed add-on comes along, so it is never left older than the recorder.
        let installed = addon_path("voice").is_ok_and(|path| path.exists());
        let addons: Vec<&str> = if installed {
            vec![VOICE_PROGRAM]
        } else {
            Vec::new()
        };
        naddle_windows::update::download_setup(VERSION, &version, &addons, &|done| {
            // A message for each whole percent is plenty.
            if done >= 1.0 || done - last.get() >= 0.01 {
                last.set(done);
                let _ = on_progress.send(done);
            }
        })
        .map_err(text)
    })
    .await
    .map_err(text)??;
    naddle_windows::update::start_setup(&setup)
        .map_err(|error| format!("The setup did not start: {error}"))?;
    app.exit(0);
    Ok(())
}

/// Moves everything in the trash to the Windows Recycle Bin, from where it can still be restored.
#[tauri::command]
pub async fn empty_trash() -> Outcome<()> {
    let root = load_config()?.clip_root;
    let done = tauri::async_runtime::spawn_blocking(move || {
        naddle_core::empty_trash(&root, |path| naddle_windows::recycle(path).map_err(text))
    })
    .await
    .map_err(text)?;
    match done.left.first() {
        None => Ok(()),
        Some((_, why)) => Err(format!(
            "{} of the clips could not be moved to the Recycle Bin and stay in the trash: {why}",
            done.left.len()
        )),
    }
}
