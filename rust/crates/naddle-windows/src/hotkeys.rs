//! System-wide hotkeys. `RegisterHotKey` must run on the thread that owns the hidden window, so
//! only the tray thread calls these.

use naddle_core::Chord;
use windows_sys::Win32::Foundation::HWND;
use windows_sys::Win32::UI::Input::KeyboardAndMouse::{
    MOD_ALT, MOD_CONTROL, MOD_NOREPEAT, MOD_SHIFT, MOD_WIN, RegisterHotKey, UnregisterHotKey,
};

/// Replaces the registered chords, after removing the `previous` ones. Returns the indexes that
/// another program already holds.
pub(crate) fn replace(window: HWND, previous: usize, chords: &[Chord]) -> Vec<usize> {
    for id in 0..previous {
        // SAFETY: the window belongs to the calling thread; an unknown id just fails.
        unsafe { UnregisterHotKey(window, id as i32) };
    }
    chords
        .iter()
        .enumerate()
        .filter_map(|(index, chord)| {
            let Some(key) = virtual_key(&chord.key) else {
                return Some(index);
            };
            let mut modifiers = MOD_NOREPEAT;
            if chord.ctrl {
                modifiers |= MOD_CONTROL;
            }
            if chord.alt {
                modifiers |= MOD_ALT;
            }
            if chord.shift {
                modifiers |= MOD_SHIFT;
            }
            if chord.win {
                modifiers |= MOD_WIN;
            }
            // SAFETY: `window` belongs to the calling thread and the arguments are plain values.
            let refused = unsafe { RegisterHotKey(window, index as i32, modifiers, key) } == 0;
            refused.then_some(index)
        })
        .collect()
}

/// The Windows virtual-key code of a canonical key name from `naddle_core::Chord`.
fn virtual_key(key: &str) -> Option<u32> {
    if let Some(number) = key.strip_prefix('F').and_then(|n| n.parse::<u32>().ok()) {
        return (1..=24).contains(&number).then(|| 0x6F + number);
    }
    if let Some(number) = key
        .strip_prefix("Numpad")
        .and_then(|n| n.parse::<u32>().ok())
    {
        return (number <= 9).then(|| 0x60 + number);
    }
    let code = match key {
        "Insert" => 0x2D,
        "Delete" => 0x2E,
        "Home" => 0x24,
        "End" => 0x23,
        "PageUp" => 0x21,
        "PageDown" => 0x22,
        "Left" => 0x25,
        "Up" => 0x26,
        "Right" => 0x27,
        "Down" => 0x28,
        "Pause" => 0x13,
        "PrintScreen" => 0x2C,
        "ScrollLock" => 0x91,
        "NumpadMultiply" => 0x6A,
        "NumpadAdd" => 0x6B,
        "NumpadSubtract" => 0x6D,
        "NumpadDecimal" => 0x6E,
        "NumpadDivide" => 0x6F,
        // Letters and digits use their ASCII codes as virtual keys.
        _ if key.len() == 1 && key.as_bytes()[0].is_ascii_alphanumeric() => {
            u32::from(key.as_bytes()[0])
        }
        _ => return None,
    };
    Some(code)
}
