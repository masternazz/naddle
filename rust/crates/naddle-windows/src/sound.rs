//! The short sound that confirms a saved clip.

use windows::Win32::Media::Audio::{PlaySoundW, SND_ALIAS, SND_ASYNC, SND_NODEFAULT};
use windows::core::w;

/// Plays the system "asterisk" sound without waiting. With no sound configured Windows plays
/// nothing, because the default beep is turned off.
pub fn play_save_sound() {
    // SAFETY: the alias is a static string that Windows looks up; nothing is kept after the call.
    unsafe {
        let _ = PlaySoundW(
            w!("SystemAsterisk"),
            None,
            SND_ALIAS | SND_ASYNC | SND_NODEFAULT,
        );
    }
}
