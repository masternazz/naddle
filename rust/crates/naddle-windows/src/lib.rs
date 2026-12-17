//! Windows APIs behind the interfaces the Host uses.

mod aac;
pub mod audio;
mod audio_streams;
mod autostart;
mod background;
mod capability;
pub mod capture;
mod clipboard;
mod com;
mod edit;
mod encoder;
mod folder;
mod foreground;
mod free_space;
mod game_library;
mod hdr;
mod hotkeys;
mod index;
pub mod media_foundation;
mod mp4;
mod noise;
mod nv12;
mod overlay;
mod overlay_paint;
mod process_audio;
mod program;
mod recorder;
mod recycle;
mod screen;
mod session;
mod single_window;
mod software;
mod sound;
pub mod speech;
pub mod system_facts;
#[cfg(test)]
mod test_clip;
mod thumbnail;
mod time;
mod tonemap;
mod tray;
mod tray_icon;
pub mod update;
mod usage;
mod video;
mod voice_stage;
mod wait;
pub mod wasapi;

pub use autostart::{set_starts_with_windows, starts_with_windows};
pub use background::{detach_piped_output, show_warning, windows_dir};
pub use capability::CapabilityError;
pub use clipboard::copy_files;
pub use edit::{ClipDetails, TrackPreview, clip_details, export_edit, sound_layout, track_preview};
pub use folder::pick_folder;
pub use foreground::{foreground, running_programs, window_owner};
pub use free_space::free_bytes;
pub use index::index_recording;
pub use noise::measure_noise;
pub use overlay::OverlayView;
pub use overlay_paint::write_overlay_sheet;
pub use process_audio::{
    ProbeReport, probe as probe_process_audio, supported as process_audio_supported,
};
pub use program::program_version;
pub use recorder::{Clip, Recorder, RecorderOptions, Started, Stats};
pub use recycle::recycle;
pub use screen::SourceHandle;
pub use session::{SessionEnd, SessionEnding};
pub use single_window::show_running_copy;
pub use sound::{
    OWN_SAVE_SOUND, OWN_SOUND_MAX_BYTES, own_save_sound, play_save_sound, save_sound_wav,
};
pub use speech::{VoiceClipper, VoiceEvent, VoiceListenerConfig};
pub use thumbnail::write_thumbnail;
pub use time::local_timestamp;
pub use tray::{MenuLine, Notifier, Shell, ShellEvent, TrayAction, TrayView};
pub use tray_icon::TrayIcon;
pub use usage::{Usage, process_usage};
pub use wasapi::playing_programs;
