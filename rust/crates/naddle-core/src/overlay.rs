//! Settings of the on-screen overlay. What it may and may not do: `docs/v3/OVERLAY.md`.

use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub enum Corner {
    TopLeft,
    #[default]
    TopRight,
    BottomLeft,
    BottomRight,
}

/// A profile can also switch it off for one game: `Overrides::hide_overlay`.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct OverlaySettings {
    pub enabled: bool,
    pub dot: bool,
    pub messages: bool,
    pub corner: Corner,
    /// The chord that opens and closes the panel, such as `Ctrl+Shift+F7`. Without one there is no
    /// panel.
    pub panel_hotkey: Option<String>,
}

impl Default for OverlaySettings {
    fn default() -> Self {
        Self {
            enabled: false,
            dot: true,
            messages: true,
            corner: Corner::default(),
            panel_hotkey: None,
        }
    }
}
