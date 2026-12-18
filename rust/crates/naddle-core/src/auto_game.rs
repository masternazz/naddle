//! Which window Auto Game may record.

use crate::{ExecutableIdentity, GameProfile, RecorderSettings, resolve_profile};
use std::path::PathBuf;
use std::time::Duration;

/// Parts of Windows and of Naddle that are never recorded as games.
const NEVER: [&str; 11] = [
    "applicationframehost.exe",
    "dwm.exe",
    "explorer.exe",
    "lockapp.exe",
    "searchhost.exe",
    "shellexperiencehost.exe",
    "startmenuexperiencehost.exe",
    "taskhostw.exe",
    "textinputhost.exe",
    "naddle-host.exe",
    "naddle-studio.exe",
];

/// Browsers and video players often go full screen, so they are never games unless the user
/// makes a profile for them.
const BROWSERS_AND_PLAYERS: &[&str] = &[
    "chrome.exe",
    "msedge.exe",
    "firefox.exe",
    "brave.exe",
    "opera.exe",
    "opera_gx.exe",
    "vivaldi.exe",
    "zen.exe",
    "vlc.exe",
    "mpv.exe",
    "mpc-hc64.exe",
    "mpc-be64.exe",
    "potplayermini64.exe",
    "spotify.exe",
    "plex.exe",
    "plex htpc.exe",
    "jellyfin media player.exe",
    "stremio.exe",
    "video.ui.exe",
    "microsoft.media.player.exe",
];

/// Programs sold on Steam that are not games, so their install folder does not make them one.
const TOOLS: &[&str] = &[
    "obs64.exe",
    "obs32.exe",
    "blender.exe",
    "wallpaper32.exe",
    "wallpaper64.exe",
    "vrmonitor.exe",
    "vrserver.exe",
    "vrdashboard.exe",
    "aseprite.exe",
    "rpgmaker.exe",
    "steamvr_room_setup.exe",
];

/// Launchers and store clients: in front before and after a game, but never the game.
const LAUNCHERS: &[&str] = &[
    "steam.exe",
    "steamwebhelper.exe",
    "leagueclientux.exe",
    "leagueclient.exe",
    "riotclientux.exe",
    "riotclientservices.exe",
    "battle.net.exe",
    "eadesktop.exe",
    "origin.exe",
    "epicgameslauncher.exe",
    "upc.exe",
    "ubisoftconnect.exe",
    "galaxyclient.exe",
    "playnite.desktopapp.exe",
    "playnite.fullscreenapp.exe",
    "robloxstudiobeta.exe",
    "rockstarlauncher.exe",
    "prismlauncher.exe",
    "minecraftlauncher.exe",
];

/// Discord and its variants, even when the user takes them off the voice chat list.
const VOICE_CHAT: &[&str] = &[
    "discord.exe",
    "discordptb.exe",
    "discordcanary.exe",
    "vesktop.exe",
];

/// A window that is in front.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GameWindow {
    pub window: isize,
    pub executable: PathBuf,
    /// Covers its whole monitor, as full-screen and borderless games do.
    pub fills_monitor: bool,
    /// The program is installed as a game (Steam, Epic, Xbox) or Windows has seen it as one.
    pub known_game: bool,
}

/// A window is a game when it covers its monitor, its program is a known game, or the user made a
/// profile for it, so a chat, music app or browser that happens to be in front is not captured. `others` are the programs whose sound
/// Naddle records as voice chat or music; like browsers and players, they are never games unless
/// the user made a profile for one.
pub fn is_game(
    candidate: &GameWindow,
    profiles: &[GameProfile],
    excluded: &[String],
    others: &[String],
) -> bool {
    let path = candidate.executable.to_string_lossy();
    let name = path.rsplit(['\\', '/']).next().unwrap_or_default();
    if NEVER
        .iter()
        .copied()
        .chain(excluded.iter().map(String::as_str))
        .any(|never| never.eq_ignore_ascii_case(name))
    {
        return false;
    }
    if has_profile(candidate, profiles) {
        return true;
    }
    if BROWSERS_AND_PLAYERS
        .iter()
        .chain(TOOLS)
        .chain(LAUNCHERS)
        .chain(VOICE_CHAT)
        .copied()
        .chain(others.iter().map(String::as_str))
        .any(|program| program.eq_ignore_ascii_case(name))
    {
        return false;
    }
    candidate.fills_monitor || candidate.known_game
}

/// How sure Naddle is that a window is the game: a profile beats everything, then a game that is
/// both known and full screen, then one that is either.
pub fn rank(candidate: &GameWindow, profiles: &[GameProfile]) -> u8 {
    if has_profile(candidate, profiles) {
        3
    } else {
        u8::from(candidate.known_game) + u8::from(candidate.fills_monitor)
    }
}

pub fn has_profile(candidate: &GameWindow, profiles: &[GameProfile]) -> bool {
    let identity = ExecutableIdentity {
        path: candidate.executable.clone(),
    };
    resolve_profile(&RecorderSettings::default(), profiles, &identity)
        .profile_name
        .is_some()
}

/// Passes a value on only once it has stayed the same for `delay`.
pub struct Settle<T> {
    delay: Duration,
    current: Option<(T, Duration)>,
}

impl<T: Clone + PartialEq> Settle<T> {
    pub fn new(delay: Duration) -> Self {
        Self {
            delay,
            current: None,
        }
    }

    pub fn observe(&mut self, value: Option<T>, now: Duration) -> Option<T> {
        match (value, &self.current) {
            (None, _) => {
                self.current = None;
                None
            }
            (Some(value), Some((held, since))) if *held == value => {
                (now.saturating_sub(*since) >= self.delay).then_some(value)
            }
            (Some(value), _) => {
                self.current = Some((value, now));
                None
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{Matcher, Overrides};

    fn window(executable: &str, fills_monitor: bool) -> GameWindow {
        GameWindow {
            window: 1,
            executable: PathBuf::from(executable),
            fills_monitor,
            known_game: false,
        }
    }

    fn profile(file: &str) -> GameProfile {
        GameProfile {
            name: file.into(),
            matcher: Matcher::FileName(file.into()),
            overrides: Overrides::default(),
        }
    }

    #[test]
    fn full_screen_browsers_and_players_are_not_games() {
        assert!(!is_game(
            &window(r"C:\Apps\chrome.exe", true),
            &[],
            &[],
            &[]
        ));
        assert!(!is_game(&window(r"C:\Apps\VLC.EXE", true), &[], &[], &[]));
        assert!(!is_game(
            &window(r"C:\Apps\Jellyfin Media Player.exe", true),
            &[],
            &[],
            &[]
        ));
    }

    #[test]
    fn a_profile_for_a_browser_wins_over_the_list() {
        let profiles = [profile("chrome.exe")];
        assert!(is_game(
            &window(r"C:\Apps\chrome.exe", false),
            &profiles,
            &[],
            &[]
        ));
    }

    #[test]
    fn full_screen_games_still_arm() {
        assert!(is_game(&window(r"C:\Games\Game.exe", true), &[], &[], &[]));
        assert!(!is_game(
            &window(r"C:\Games\Game.exe", false),
            &[],
            &[],
            &[]
        ));
    }

    fn known(executable: &str, fills_monitor: bool) -> GameWindow {
        GameWindow {
            known_game: true,
            ..window(executable, fills_monitor)
        }
    }

    #[test]
    fn a_known_game_is_a_game_even_in_a_window() {
        assert!(is_game(&known(r"C:\Games\game.exe", false), &[], &[], &[]));
        assert!(!is_game(&window(r"C:\Apps\tool.exe", false), &[], &[], &[]));
    }

    #[test]
    fn a_known_game_on_the_chat_music_or_browser_lists_is_not_a_game() {
        let others = ["Discord.exe".to_string()];
        assert!(!is_game(
            &known(r"C:\Games\Discord.exe", false),
            &[],
            &[],
            &others
        ));
        assert!(!is_game(
            &known(r"C:\Games\chrome.exe", true),
            &[],
            &[],
            &[]
        ));
    }

    #[test]
    fn tools_sold_on_steam_are_not_games_unless_they_have_a_profile() {
        let obs = known(
            r"D:\SteamLibrary\steamapps\common\OBS Studio\bin\64bit\obs64.exe",
            false,
        );
        assert!(!is_game(&obs, &[], &[], &[]));
        assert!(is_game(&obs, &[profile("obs64.exe")], &[], &[]));
    }

    #[test]
    fn launchers_are_not_games_unless_they_have_a_profile() {
        let client = known(r"E:\Riot Games\League of Legends\LeagueClientUx.exe", false);
        assert!(!is_game(&client, &[], &[], &[]));
        assert!(!is_game(
            &window(r"C:\Steam\steamwebhelper.exe", true),
            &[],
            &[],
            &[]
        ));
        assert!(is_game(&client, &[profile("LeagueClientUx.exe")], &[], &[]));
    }

    #[test]
    fn discord_is_never_a_game_even_off_the_voice_list() {
        for exe in [
            "Discord.exe",
            "DiscordPTB.exe",
            "DiscordCanary.exe",
            "Vesktop.exe",
        ] {
            assert!(!is_game(&known(exe, true), &[], &[], &[]), "{exe}");
        }
    }

    #[test]
    fn a_profile_ranks_first_then_known_and_full_screen() {
        let profiles = [profile("special.exe")];
        assert_eq!(rank(&window(r"C:\Apps\special.exe", false), &profiles), 3);
        assert_eq!(rank(&known(r"C:\Games\game.exe", true), &profiles), 2);
        assert_eq!(rank(&known(r"C:\Games\game.exe", false), &profiles), 1);
        assert_eq!(rank(&window(r"C:\Games\game.exe", true), &profiles), 1);
        assert_eq!(rank(&window(r"C:\Apps\tool.exe", false), &profiles), 0);
    }

    #[test]
    fn chat_and_music_programs_are_not_games_unless_they_have_a_profile() {
        let others = ["Discord.exe".to_string()];
        let discord = window(r"C:\Users\x\AppData\Local\Discord\app-1\Discord.exe", true);
        assert!(!is_game(&discord, &[], &[], &others));
        let lower = ["discord.exe".to_string()];
        assert!(!is_game(&discord, &[], &[], &lower));
        assert!(is_game(&discord, &[profile("Discord.exe")], &[], &others));
        assert!(is_game(
            &window(r"C:\Games\game.exe", true),
            &[],
            &[],
            &others
        ));
    }
}
