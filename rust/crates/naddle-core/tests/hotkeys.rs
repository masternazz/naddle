mod common;
use naddle_core::{
    Chord, Document, HotkeyAction, HotkeyBinding, V3Config, default_hotkeys, parse_window_value,
    window_value,
};
use std::path::{Path, PathBuf};

#[test]
fn chords_read_in_any_order_and_print_canonically() {
    assert_eq!(
        Chord::parse("shift+ctrl+f8").unwrap().to_string(),
        "Ctrl+Shift+F8"
    );
    assert_eq!(
        Chord::parse("Win+pageup").unwrap().to_string(),
        "Win+PageUp"
    );
}

#[test]
fn letters_digits_and_arrows_need_a_modifier_other_than_shift() {
    assert!(Chord::parse("A").is_err());
    assert!(Chord::parse("Shift+5").is_err());
    assert!(Chord::parse("Shift+Left").is_err());
    assert!(Chord::parse("Alt+Left").is_ok());
    assert!(Chord::parse("Ctrl+Shift+A").is_ok());
    assert!(Chord::parse("Insert").is_ok());
    assert!(Chord::parse("F24").is_ok());
}

#[test]
fn f12_unknown_keys_and_two_keys_are_refused() {
    assert!(Chord::parse("Ctrl+F12").is_err());
    assert!(Chord::parse("Ctrl+F25").is_err());
    assert!(Chord::parse("Ctrl+Esc").is_err());
    assert!(Chord::parse("Ctrl+A+B").is_err());
    assert!(Chord::parse("Ctrl").is_err());
}

#[test]
fn saves_must_be_five_to_1200_seconds_and_chords_unique() {
    let mut config = V3Config::new(PathBuf::from(r"C:\Clips"));
    config.hotkeys = vec![HotkeyBinding {
        keys: "Ctrl+F7".into(),
        action: HotkeyAction::SaveReplay { seconds: 4 },
    }];
    assert!(Document::validate(&config).is_err());
    config.hotkeys[0].action = HotkeyAction::SaveReplay { seconds: 1200 };
    assert!(Document::validate(&config).is_ok());

    config.hotkeys.push(HotkeyBinding {
        keys: "ctrl+f7".into(),
        action: HotkeyAction::Marker,
    });
    assert!(Document::validate(&config).is_err());
}

#[test]
fn an_empty_list_is_allowed_and_a_missing_one_is_the_defaults() {
    let mut config = common::config();
    config.hotkeys.clear();
    assert!(Document::validate(&config).is_ok());

    let mut value = serde_json::to_value(common::config()).unwrap();
    value.as_object_mut().unwrap().remove("hotkeys");
    let loaded: V3Config = serde_json::from_value(value).unwrap();
    assert_eq!(loaded.hotkeys, default_hotkeys());
}

#[test]
fn window_values_keep_the_handle_and_the_program() {
    let value = window_value(0x1a2b, Path::new(r"C:\Games\game.exe"));
    assert_eq!(value, r"window:0x1a2b:C:\Games\game.exe");
    assert_eq!(
        parse_window_value(&value),
        Some((0x1a2b, PathBuf::from(r"C:\Games\game.exe")))
    );
    assert_eq!(parse_window_value("window:0x1a2b"), None);
}
