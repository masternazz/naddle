use std::fmt;
use windows_sys::Win32::Foundation::HWND;
use windows_sys::Win32::UI::Input::KeyboardAndMouse::{
    MOD_CONTROL, MOD_NOREPEAT, MOD_SHIFT, RegisterHotKey, VK_F1,
};

/// A system-wide key chord.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Hotkey {
    function_key: u16,
}

impl Hotkey {
    /// Ctrl+Shift+F`number`, for F1 to F24.
    pub const fn ctrl_shift_function(number: u16) -> Self {
        assert!(number >= 1 && number <= 24);
        Self {
            function_key: number,
        }
    }
}

impl fmt::Display for Hotkey {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "Ctrl+Shift+F{}", self.function_key)
    }
}

/// Registers each chord to `window` under its index. Returns the indexes another program holds.
/// Windows releases them when the window is destroyed.
pub(crate) fn register(window: HWND, hotkeys: &[Hotkey]) -> Vec<usize> {
    (0..hotkeys.len())
        .filter(|&index| {
            let key = VK_F1 + hotkeys[index].function_key - 1;
            // SAFETY: `window` belongs to the calling thread and the arguments are plain values.
            unsafe {
                RegisterHotKey(
                    window,
                    index as i32,
                    MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT,
                    u32::from(key),
                ) == 0
            }
        })
        .collect()
}
