//! Which programs are installed as games: by Steam, Epic or the Xbox app, or seen as one by Windows'
//! Game Bar. Only paths, files and the registry are read, never the game's process.

use std::collections::HashSet;
use std::path::Path;
use std::sync::{Mutex, PoisonError};
use std::time::{Duration, Instant};

/// Crash reporters, anti-cheat services, installers and redistributables that sit in a game's folder.
const HELPERS: [&str; 12] = [
    "crashhandler",
    "crashreport",
    "crashpad",
    "crash_reporter",
    "crashsender",
    "easyanticheat",
    "battleye",
    "beservice",
    "redist",
    "prereq",
    "dxsetup",
    "unins",
];

/// The Epic and Windows lists are read again at most this often.
const REFRESH: Duration = Duration::from_secs(60);

static LISTS: Mutex<Option<(Instant, Lists)>> = Mutex::new(None);

/// Paths are lowercase with backslashes, as `normalise` gives them.
#[derive(Default)]
struct Lists {
    /// Epic install folders.
    epic: Vec<String>,
    /// The programs Windows' Game Bar has seen as games.
    seen: HashSet<String>,
}

pub fn is_known_game(exe: &Path) -> bool {
    let path = normalise(&exe.to_string_lossy());
    let mut cache = LISTS.lock().unwrap_or_else(PoisonError::into_inner);
    if cache
        .as_ref()
        .is_some_and(|(read, _)| read.elapsed() >= REFRESH)
    {
        *cache = None;
    }
    let (_, lists) = cache.get_or_insert_with(|| (Instant::now(), Lists::read()));
    known(&path, lists)
}

fn normalise(path: &str) -> String {
    path.to_lowercase().replace('/', "\\")
}

fn known(path: &str, lists: &Lists) -> bool {
    let name = path.rsplit('\\').next().unwrap_or_default();
    if name.starts_with("setup") || HELPERS.iter().any(|helper| name.contains(helper)) {
        return false;
    }
    below(path, r"\steamapps\common\")
        || below(path, r"\xboxgames\")
        || lists.epic.iter().any(|root| {
            path.strip_prefix(root.as_str())
                .is_some_and(|rest| rest.starts_with('\\'))
        })
        || lists.seen.contains(path)
}

/// Whether the path has `marker` with at least one folder, the game's, between it and the file.
fn below(path: &str, marker: &str) -> bool {
    path.find(marker)
        .is_some_and(|at| path[at + marker.len()..].contains('\\'))
}

impl Lists {
    fn read() -> Self {
        Self {
            epic: epic_installs(),
            seen: seen_by_windows(),
        }
    }
}

fn epic_installs() -> Vec<String> {
    let Some(data) = std::env::var_os("ProgramData") else {
        return Vec::new();
    };
    let folder = Path::new(&data).join(r"Epic\EpicGamesLauncher\Data\Manifests");
    let Ok(entries) = std::fs::read_dir(folder) else {
        return Vec::new();
    };
    entries
        .flatten()
        .map(|entry| entry.path())
        .filter(|path| {
            path.extension()
                .is_some_and(|ext| ext.eq_ignore_ascii_case("item"))
        })
        .filter_map(|path| epic_install(&std::fs::read_to_string(path).ok()?))
        .collect()
}

/// The install folder of an Epic manifest, if it is a game.
fn epic_install(manifest: &str) -> Option<String> {
    let item: serde_json::Value = serde_json::from_str(manifest).ok()?;
    let game = item["AppCategories"]
        .as_array()?
        .iter()
        .any(|category| category == "games");
    if !game || item["bIsApplication"] == false {
        return None;
    }
    let root = normalise(item["InstallLocation"].as_str()?);
    let root = root.trim_end_matches('\\');
    // A drive root would make every program on the drive a game.
    root.contains('\\').then(|| root.to_owned())
}

/// A registry string ends at its first NUL; some are stored with more than one.
fn until_nul(wide: &[u16]) -> String {
    let end = wide.iter().position(|&c| c == 0).unwrap_or(wide.len());
    String::from_utf16_lossy(&wide[..end])
}

/// The `MatchedExeFullPath` values under `HKCU\System\GameConfigStore\Children`: undocumented,
/// but where Game Bar keeps the games it has seen.
fn seen_by_windows() -> HashSet<String> {
    use windows::Win32::Foundation::ERROR_SUCCESS;
    use windows::Win32::System::Registry::{
        HKEY, HKEY_CURRENT_USER, KEY_READ, RRF_RT_REG_SZ, RegCloseKey, RegEnumKeyExW, RegGetValueW,
        RegOpenKeyExW,
    };
    use windows::core::{PCWSTR, PWSTR, w};

    let mut seen = HashSet::new();
    let mut children = HKEY::default();
    // SAFETY: every buffer is a local whose size is passed in; the key is closed before returning.
    unsafe {
        if RegOpenKeyExW(
            HKEY_CURRENT_USER,
            w!(r"System\GameConfigStore\Children"),
            None,
            KEY_READ,
            &mut children,
        ) != ERROR_SUCCESS
        {
            return seen;
        }
        for index in 0.. {
            let mut name = [0u16; 256];
            let mut length = name.len() as u32;
            if RegEnumKeyExW(
                children,
                index,
                Some(PWSTR(name.as_mut_ptr())),
                &mut length,
                None,
                None,
                None,
                None,
            ) != ERROR_SUCCESS
            {
                break;
            }
            let mut path = [0u16; 1024];
            let mut size = size_of_val(&path) as u32;
            if RegGetValueW(
                children,
                PCWSTR(name.as_ptr()),
                w!("MatchedExeFullPath"),
                RRF_RT_REG_SZ,
                None,
                Some(path.as_mut_ptr().cast()),
                Some(&mut size),
            ) == ERROR_SUCCESS
            {
                seen.insert(normalise(&until_nul(&path)));
            }
        }
        let _ = RegCloseKey(children);
    }
    seen
}

#[cfg(test)]
mod tests {
    use super::*;

    fn by_path(exe: &str) -> bool {
        known(&normalise(exe), &Lists::default())
    }

    #[test]
    fn games_in_a_steam_library_are_known() {
        assert!(by_path(
            r"D:\SteamLibrary\steamapps\common\Some Game\bin\game.exe"
        ));
        assert!(by_path(
            r"d:/steamlibrary/SteamApps/Common/Some Game/game.exe"
        ));
        assert!(!by_path(r"C:\Program Files (x86)\Steam\steam.exe"));
        assert!(!by_path(
            r"C:\Program Files (x86)\Steam\bin\cef\cef.win7x64\steamwebhelper.exe"
        ));
        assert!(!by_path(r"D:\SteamLibrary\steamapps\common\stray.exe"));
    }

    #[test]
    fn helpers_in_a_game_folder_are_not_games() {
        for helper in [
            "UnityCrashHandler64.exe",
            "EasyAntiCheat_EOS_Setup.exe",
            "BEService_x64.exe",
            "unins000.exe",
            "setup.exe",
            "_CommonRedist.exe",
        ] {
            let exe = format!(r"D:\SteamLibrary\steamapps\common\Some Game\{helper}");
            assert!(!by_path(&exe), "{helper}");
        }
    }

    #[test]
    fn games_with_crash_in_their_name_are_still_games() {
        assert!(by_path(
            r"D:\SteamLibrary\steamapps\common\Crash\CrashBandicoot.exe"
        ));
        for helper in [
            "CrashHandler.exe",
            "CrashReportClient.exe",
            "crashpad_handler.exe",
            "crash_reporter.exe",
            "CrashSender1403.exe",
        ] {
            let exe = format!(r"D:\SteamLibrary\steamapps\common\Crash\{helper}");
            assert!(!by_path(&exe), "{helper}");
        }
    }

    #[test]
    fn xbox_app_games_are_known() {
        assert!(by_path(r"E:\XboxGames\Game\Content\game.exe"));
        assert!(!by_path(r"E:\XboxGames\game.exe"));
    }

    #[test]
    fn epic_games_and_games_windows_has_seen_are_known() {
        let manifest = r#"{
            "AppCategories": ["public", "games", "applications"],
            "bIsApplication": true,
            "InstallLocation": "C:\\Program Files\\Epic Games\\SomeGame"
        }"#;
        let root = epic_install(manifest).unwrap();
        assert_eq!(root, r"c:\program files\epic games\somegame");
        let lists = Lists {
            epic: vec![root],
            seen: [normalise(r"F:\Other\Game.exe")].into(),
        };
        let known = |exe: &str| known(&normalise(exe), &lists);
        assert!(known(
            r"C:\Program Files\Epic Games\SomeGame\Bin\Win64\Game.exe"
        ));
        assert!(!known(r"C:\Program Files\Epic Games\SomeGameTool\tool.exe"));
        assert!(!known(
            r"C:\Program Files\Epic Games\SomeGame\CrashReporter.exe"
        ));
        assert!(known(r"f:\other\game.exe"));
        assert!(!known(r"F:\Other\Tool.exe"));
    }

    #[test]
    fn epic_add_ons_tools_and_odd_files_are_not_games() {
        let addon = r#"{"AppCategories": ["addons"], "InstallLocation": "C:\\A"}"#;
        let tool =
            r#"{"AppCategories": ["games"], "bIsApplication": false, "InstallLocation": "C:\\B"}"#;
        let missing = r#"{"AppCategories": ["games"]}"#;
        let drive = r#"{"AppCategories": ["games"], "InstallLocation": "C:\\"}"#;
        for manifest in [addon, tool, missing, drive, "not json"] {
            assert_eq!(epic_install(manifest), None, "{manifest}");
        }
    }

    #[test]
    fn registry_strings_end_at_their_first_nul() {
        let wide = |text: &str| text.encode_utf16().collect::<Vec<_>>();
        assert_eq!(until_nul(&wide("C:\\a.exe\0\0\0")), r"C:\a.exe");
        assert_eq!(until_nul(&wide("C:\\a.exe\0junk")), r"C:\a.exe");
        assert_eq!(until_nul(&wide("C:\\a.exe")), r"C:\a.exe");
    }

    /// By hand on a real PC: `NADDLE_CHECK_EXE="C:\a.exe;D:\b.exe" cargo test -p naddle-windows
    /// lists_this_pcs_known_games -- --ignored --nocapture`.
    #[test]
    #[ignore = "reads this PC's real game lists"]
    fn lists_this_pcs_known_games() {
        // Fills the cache the way Auto Game does, then reads its sizes.
        is_known_game(Path::new(""));
        {
            let cache = LISTS.lock().unwrap_or_else(PoisonError::into_inner);
            let (_, lists) = cache.as_ref().expect("filled above");
            println!("epic={} windows={}", lists.epic.len(), lists.seen.len());
        }
        let paths = std::env::var("NADDLE_CHECK_EXE").unwrap_or_default();
        for path in paths.split(';').filter(|path| !path.is_empty()) {
            println!("{path} -> known={}", is_known_game(Path::new(path)));
        }
    }

    #[test]
    fn reading_the_lists_never_fails() {
        assert!(!is_known_game(Path::new(r"C:\Nowhere\tool.exe")));
    }
}
