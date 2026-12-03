// Release builds open no console window.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod commands;

fn main() {
    tauri::Builder::default()
        .setup(|app| {
            // Unreadable settings are reported by the window, so they must not stop it opening.
            let _ = commands::allow_clip_folder(app.handle());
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
            commands::recommended_quality,
            commands::v2_state,
            commands::v2_import,
            commands::v2_undo,
            commands::list_clips,
            commands::set_favorite,
            commands::trash_clip,
            commands::restore_clip,
            commands::reveal_clip,
            commands::trim_clip,
            commands::thumbnail,
            commands::copy_clip,
            commands::clip_markers,
            commands::channel_levels,
            commands::measure_noise,
            commands::get_autostart,
            commands::set_autostart,
        ])
        .run(tauri::generate_context!())
        .expect("Naddle Studio could not start");
}
