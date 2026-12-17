// Release builds open no console window.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use std::ffi::OsString;
use std::path::PathBuf;

mod commands;
mod edit_commands;

/// The same name as in tauri.conf.json.
const WINDOW_CLASS: &str = "NaddleStudio";

/// On a small screen (1366x768, 1280x800) the window is taller than the space above the taskbar,
/// and its bottom would be cut off: it opens maximized there instead.
fn fit_screen(app: &tauri::App) {
    use tauri::Manager;
    let Some(window) = app.get_webview_window("main") else {
        return;
    };
    let (Ok(size), Ok(Some(monitor))) = (window.outer_size(), window.current_monitor()) else {
        return;
    };
    let area = monitor.work_area().size;
    if size.width > area.width || size.height > area.height {
        let _ = window.maximize();
    }
}

/// The file after `--clip`, when the recorder started Studio to show a clip.
fn clip_argument(args: impl Iterator<Item = OsString>) -> Option<PathBuf> {
    args.skip_while(|arg| arg != "--clip")
        .nth(1)
        .map(PathBuf::from)
}

fn main() {
    // One window, however Naddle is opened.
    if naddle_windows::show_running_copy(WINDOW_CLASS) {
        return;
    }
    tauri::Builder::default()
        .manage(commands::StartClip(std::sync::Mutex::new(clip_argument(
            std::env::args_os().skip(1),
        ))))
        .setup(|app| {
            // Unreadable settings are reported by the window, so they must not stop it opening.
            let _ = commands::allow_clip_folder(app.handle());
            let _ = edit_commands::prepare_previews(app.handle());
            fit_screen(app);
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            commands::get_status,
            commands::start_recorder,
            commands::save_replay,
            commands::set_paused,
            commands::start_recording,
            commands::stop_recording,
            commands::get_settings,
            commands::save_settings,
            commands::list_displays,
            commands::list_audio_devices,
            commands::playing_programs,
            commands::running_programs,
            commands::pick_folder,
            commands::recommended_quality,
            commands::v2_state,
            commands::v2_import,
            commands::v2_undo,
            commands::list_clips,
            commands::set_favorite,
            commands::trash_clip,
            commands::restore_clip,
            commands::empty_trash,
            commands::rename_clip,
            commands::reveal_clip,
            commands::thumbnail,
            commands::copy_clip,
            commands::clip_markers,
            commands::start_clip,
            edit_commands::clip_details,
            edit_commands::track_preview,
            edit_commands::export_edit,
            edit_commands::cancel_edit,
            edit_commands::close_editor,
            edit_commands::save_edit_choices,
            commands::channel_levels,
            commands::measure_noise,
            commands::get_autostart,
            commands::set_autostart,
            commands::app_version,
            commands::check_update,
            commands::install_update,
            commands::addons,
            commands::install_addon,
            commands::remove_addon,
            commands::play_save_sound,
            commands::choose_save_sound,
        ])
        .run(tauri::generate_context!())
        .expect("Naddle Studio could not start");
}

#[cfg(test)]
#[test]
fn the_window_has_the_class_a_second_copy_looks_for() {
    let window = format!("\"windowClassname\": \"{WINDOW_CLASS}\"");
    assert!(include_str!("../tauri.conf.json").contains(&window));
}

#[cfg(test)]
#[test]
fn the_clip_comes_after_its_switch() {
    let args = |list: &[&str]| clip_argument(list.iter().map(std::ffi::OsString::from));
    assert_eq!(
        args(&["--clip", r"C:\c b.mp4"]),
        Some(PathBuf::from(r"C:\c b.mp4"))
    );
    assert_eq!(args(&["--clip"]), None);
    assert_eq!(args(&[]), None);
}
