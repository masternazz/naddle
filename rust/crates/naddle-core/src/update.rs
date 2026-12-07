//! Which release on GitHub is newer than the running Naddle, and the checks around downloading it.
//! The network itself is in `naddle-windows`.

use serde::{Deserialize, Serialize};
use std::path::Path;

/// Where the releases are listed.
pub const RELEASES_URL: &str = "https://api.github.com/repos/masternazz/naddle/releases";
/// The checksum file attached to each release.
pub const SUMS_FILE: &str = "SHA256SUMS.txt";
/// Seconds between two checks of the recorder.
pub const CHECK_EVERY_SECONDS: u64 = 24 * 60 * 60;

/// A version by the rules of semantic versioning: `1.2.3`, `1.2.3-alpha.1`. A leading `v` and
/// build metadata (`+...`) are ignored.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Version {
    core: [u64; 3],
    /// Declared before `pre`, so that `1.0.0-alpha` (false) sorts below `1.0.0` (true).
    release: bool,
    pre: Vec<Part>,
}

/// A numeric part sorts below a text part, as semver says.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord)]
enum Part {
    Number(u64),
    Text(String),
}

impl Version {
    pub fn parse(text: &str) -> Option<Self> {
        let text = text.trim();
        let text = text.strip_prefix(['v', 'V']).unwrap_or(text);
        let text = text.split_once('+').map_or(text, |(version, _)| version);
        let (core, pre) = match text.split_once('-') {
            Some((core, pre)) => (core, Some(pre)),
            None => (text, None),
        };
        let numbers: Vec<u64> = core
            .split('.')
            .map(|part| {
                if digits(part) {
                    part.parse().ok()
                } else {
                    None
                }
            })
            .collect::<Option<_>>()?;
        let core: [u64; 3] = numbers.try_into().ok()?;
        let pre = match pre {
            None => Vec::new(),
            Some(pre) => pre
                .split('.')
                .map(|part| match part {
                    "" => None,
                    _ if digits(part) => part.parse().ok().map(Part::Number),
                    _ if part.chars().all(|c| c.is_ascii_alphanumeric() || c == '-') => {
                        Some(Part::Text(part.into()))
                    }
                    _ => None,
                })
                .collect::<Option<_>>()?,
        };
        Some(Self {
            core,
            release: pre.is_empty(),
            pre,
        })
    }

    /// An alpha, beta or other pre-release.
    pub fn is_test(&self) -> bool {
        !self.release
    }
}

fn digits(text: &str) -> bool {
    !text.is_empty() && text.bytes().all(|b| b.is_ascii_digit())
}

/// The parts of a release in GitHub's list that Naddle reads. Everything else is ignored.
#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
pub struct Release {
    pub tag_name: String,
    #[serde(default)]
    pub body: Option<String>,
    #[serde(default)]
    pub draft: bool,
    #[serde(default)]
    pub prerelease: bool,
    #[serde(default)]
    pub assets: Vec<Asset>,
}

#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
pub struct Asset {
    pub name: String,
    pub size: u64,
    pub browser_download_url: String,
}

impl Release {
    /// The tag without its `v`, as it is shown: `0.5.0-alpha.1`.
    pub fn version_text(&self) -> &str {
        let tag = self.tag_name.trim();
        tag.strip_prefix(['v', 'V']).unwrap_or(tag)
    }

    /// The release notes as GitHub keeps them (Markdown). Shown as plain text, never as HTML.
    pub fn notes(&self) -> &str {
        self.body.as_deref().unwrap_or("").trim()
    }

    fn is_test(&self, version: &Version) -> bool {
        self.prerelease || version.is_test()
    }

    /// `Naddle-Setup-<version>.exe`. The packaging script names it after the program's version,
    /// which leaves out the tag's `-alpha.1`, so that name is accepted too.
    pub fn setup(&self) -> Option<&Asset> {
        let full = self.version_text();
        let program = full.split(['-', '+']).next().unwrap_or(full);
        [full, program].iter().find_map(|version| {
            let name = format!("Naddle-Setup-{version}.exe");
            self.asset(&name)
        })
    }

    pub fn sums(&self) -> Option<&Asset> {
        self.asset(SUMS_FILE)
    }

    fn asset(&self, name: &str) -> Option<&Asset> {
        self.assets.iter().find(|asset| asset.name == name)
    }
}

/// GitHub's list of releases.
pub fn parse_releases(json: &str) -> Result<Vec<Release>, String> {
    serde_json::from_str(json)
        .map_err(|error| format!("the list of releases is unreadable: {error}"))
}

/// The newest release above `running`, drafts left out. Test versions (alpha, beta, or marked as a
/// pre-release on GitHub) only when `test_versions` is on. `None` when `running` does not parse.
pub fn newest_release<'a>(
    releases: &'a [Release],
    running: &str,
    test_versions: bool,
) -> Option<&'a Release> {
    let running = Version::parse(running)?;
    releases
        .iter()
        .filter(|release| !release.draft)
        .filter_map(|release| Some((Version::parse(release.version_text())?, release)))
        .filter(|(version, release)| test_versions || !release.is_test(version))
        .filter(|(version, _)| *version > running)
        .max_by(|a, b| a.0.cmp(&b.0))
        .map(|(_, release)| release)
}

/// The newest of `versions` (already announced) that is above `running` and allowed. Lets the
/// recorder show a known update without asking GitHub again.
pub fn newest_known<'a>(
    versions: &'a [String],
    running: &str,
    test_versions: bool,
) -> Option<&'a str> {
    let running = Version::parse(running)?;
    versions
        .iter()
        .filter_map(|text| Some((Version::parse(text)?, text.as_str())))
        .filter(|(version, _)| (test_versions || !version.is_test()) && *version > running)
        .max_by(|a, b| a.0.cmp(&b.0))
        .map(|(_, text)| text)
}

/// The SHA-256 (lowercase hex) that a `sha256sum`-style file gives for `file`:
/// `<64 hex digits>  <name>` or `<64 hex digits> *<name>`.
pub fn expected_sha256(sums: &str, file: &str) -> Option<String> {
    sums.lines().find_map(|line| {
        let (hash, name) = line.trim().split_once(char::is_whitespace)?;
        let name = name.trim_start();
        let name = name.strip_prefix('*').unwrap_or(name);
        let ok = hash.len() == 64 && hash.bytes().all(|b| b.is_ascii_hexdigit());
        (ok && name == file).then(|| hash.to_ascii_lowercase())
    })
}

/// The parts of a URL that WinHTTP needs.
#[derive(Debug, PartialEq, Eq)]
pub struct WebAddress {
    pub secure: bool,
    pub host: String,
    pub port: u16,
    /// With the query, starting with `/`.
    pub path: String,
}

/// Splits a URL that Naddle may fetch: `https://` only, except `http://localhost` and
/// `http://127.0.0.1` when `test_server` is set (the `NADDLE_UPDATE_URL` override for tests).
pub fn web_address(url: &str, test_server: bool) -> Option<WebAddress> {
    let (secure, rest) = match url.split_once("://")? {
        ("https", rest) => (true, rest),
        ("http", rest) if test_server => (false, rest),
        _ => return None,
    };
    let (authority, path) = match rest.find(['/', '?']) {
        Some(at) => (&rest[..at], &rest[at..]),
        None => (rest, "/"),
    };
    let path = if path.starts_with('?') {
        format!("/{path}")
    } else {
        path.into()
    };
    let (host, port) = match authority.rsplit_once(':') {
        Some((host, port)) if digits(port) => (host, port.parse().ok()?),
        Some(_) => return None,
        None => (authority, if secure { 443 } else { 80 }),
    };
    let fine = |c: char| c.is_ascii_alphanumeric() || c == '.' || c == '-';
    if host.is_empty() || !host.chars().all(fine) || path.contains(char::is_whitespace) {
        return None;
    }
    if !secure && !matches!(host, "localhost" | "127.0.0.1") {
        return None;
    }
    Some(WebAddress {
        secure,
        host: host.into(),
        port,
        path,
    })
}

/// What the recorder remembers between checks, in a small file beside the settings.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct UpdateState {
    /// Seconds since 1970 of the last check that got an answer.
    #[serde(default)]
    pub last_check: Option<u64>,
    /// Versions the tray has already announced, each once.
    #[serde(default)]
    pub announced: Vec<String>,
}

impl UpdateState {
    /// The file's state; empty if it is missing or unreadable, which only means an earlier check.
    pub fn load(path: &Path) -> Self {
        std::fs::read(path)
            .ok()
            .and_then(|bytes| serde_json::from_slice(&bytes).ok())
            .unwrap_or_default()
    }

    pub fn save(&self, path: &Path) -> std::io::Result<()> {
        let text = serde_json::to_vec_pretty(self).map_err(std::io::Error::other)?;
        std::fs::write(path, text)
    }

    /// A day after the last answer, or at once if there was none. A clock set back counts as due.
    pub fn check_due(&self, now: u64) -> bool {
        self.last_check
            .is_none_or(|last| now < last || now - last >= CHECK_EVERY_SECONDS)
    }

    /// Notes `version` as announced. True the first time only.
    pub fn announce(&mut self, version: &str) -> bool {
        if self.announced.iter().any(|known| known == version) {
            return false;
        }
        self.announced.push(version.into());
        true
    }
}

/// Settings of the update check, in `config.json`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct UpdateSettings {
    /// Ask GitHub once a day whether there is a newer Naddle.
    #[serde(default = "yes")]
    pub check: bool,
    /// Offer alpha and beta versions too. On by default: every release so far is one.
    #[serde(default = "yes")]
    pub test_versions: bool,
}

fn yes() -> bool {
    true
}

impl Default for UpdateSettings {
    fn default() -> Self {
        Self {
            check: true,
            test_versions: true,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn v(text: &str) -> Version {
        Version::parse(text).unwrap_or_else(|| panic!("{text} should parse"))
    }

    #[test]
    fn versions_sort_by_semver_rules() {
        // The order from the semver specification, plus Naddle's own tags.
        let ordered = [
            "0.4.0",
            "v0.5.0-alpha",
            "0.5.0-alpha.1",
            "0.5.0-alpha.2",
            "0.5.0-alpha.10",
            "0.5.0-alpha.beta",
            "0.5.0-beta",
            "0.5.0-beta.2",
            "0.5.0-beta.11",
            "0.5.0-rc.1",
            "0.5.0",
            "0.5.1-alpha.1",
            "0.10.0",
            "1.0.0",
        ];
        for pair in ordered.windows(2) {
            assert!(v(pair[0]) < v(pair[1]), "{} < {}", pair[0], pair[1]);
        }
        assert_eq!(v("v1.2.3+build.5"), v("1.2.3"));
        assert!(v("0.5.0-alpha.1").is_test() && !v("0.5.0").is_test());
        for bad in [
            "",
            "1.2",
            "1.2.3.4",
            "1.x.3",
            "1.2.3-",
            "1.2.3-a..b",
            "1.2.3-a b",
        ] {
            assert_eq!(Version::parse(bad), None, "{bad}");
        }
    }

    fn release(tag: &str, draft: bool, prerelease: bool) -> Release {
        Release {
            tag_name: tag.into(),
            body: None,
            draft,
            prerelease,
            assets: Vec::new(),
        }
    }

    #[test]
    fn the_newest_allowed_release_above_the_running_one_is_chosen() {
        let releases = [
            release("v0.4.0-alpha.1", false, true),
            release("v0.6.0-alpha.1", true, true),
            release("v0.5.0-alpha.2", false, true),
            release("v0.5.0-alpha.10", false, true),
            release("v0.3.0", false, false),
            release("nightly", false, true),
        ];
        let tag = |running, test| newest_release(&releases, running, test).map(|r| &*r.tag_name);
        // The draft is skipped; alpha.10 is above alpha.2.
        assert_eq!(tag("0.4.0", true), Some("v0.5.0-alpha.10"));
        // Without test versions only real releases count, and 0.3.0 is not newer.
        assert_eq!(tag("0.4.0", false), None);
        assert_eq!(tag("0.2.9", false), Some("v0.3.0"));
        // A release counts higher than its own pre-releases.
        assert_eq!(tag("0.5.0", true), None);
        assert_eq!(tag("0.5.0-alpha.10", true), None);
        assert_eq!(tag("0.5.0-alpha.3", true), Some("v0.5.0-alpha.10"));
        assert_eq!(tag("not a version", true), None);
        // GitHub's pre-release mark alone makes it a test version.
        let marked = [release("v0.9.0", false, true)];
        assert_eq!(newest_release(&marked, "0.5.0", false), None);
        assert!(newest_release(&marked, "0.5.0", true).is_some());
    }

    #[test]
    fn known_updates_follow_the_same_rules() {
        let known = ["0.5.0-alpha.1".to_string(), "0.4.2".into(), "junk".into()];
        assert_eq!(newest_known(&known, "0.4.0", true), Some("0.5.0-alpha.1"));
        assert_eq!(newest_known(&known, "0.4.0", false), Some("0.4.2"));
        assert_eq!(newest_known(&known, "0.5.0", true), None);
    }

    #[test]
    fn github_json_is_read_and_unknown_fields_are_ignored() {
        let json = r#"[{"url":"x","tag_name":"v0.5.0-alpha.1","name":"Naddle 0.5.0","draft":false,
            "prerelease":true,"body":"<b>New</b>\r\n- tray","author":{"login":"a"},
            "assets":[{"name":"Naddle-Setup-0.5.0.exe","size":123,"content_type":"x",
              "browser_download_url":"https://github.com/masternazz/naddle/releases/download/v0.5.0-alpha.1/Naddle-Setup-0.5.0.exe"},
              {"name":"SHA256SUMS.txt","size":90,"browser_download_url":"https://github.com/s"}]},
            {"tag_name":"v0.1.0","body":null,"draft":false,"prerelease":false,"assets":[]}]"#;
        let releases = parse_releases(json).unwrap();
        assert_eq!(releases.len(), 2);
        let first = &releases[0];
        assert_eq!(first.version_text(), "0.5.0-alpha.1");
        assert_eq!(first.notes(), "<b>New</b>\r\n- tray");
        assert_eq!(first.setup().map(|a| a.size), Some(123));
        assert_eq!(first.sums().map(|a| a.size), Some(90));
        assert_eq!(releases[1].notes(), "");
        assert_eq!(releases[1].setup(), None);
        assert!(parse_releases(r#"{"message":"Not Found"}"#).is_err());
    }

    #[test]
    fn the_checksum_line_for_the_file_is_found() {
        let hash = "AB".repeat(32);
        let sums = format!(
            "{}  Naddle-Setup-0.4.0.exe\n{hash} *Naddle-Setup-0.5.0.exe\r\nshort  Naddle-Setup-0.6.0.exe\n",
            "0".repeat(64)
        );
        assert_eq!(
            expected_sha256(&sums, "Naddle-Setup-0.5.0.exe"),
            Some("ab".repeat(32))
        );
        assert_eq!(
            expected_sha256(&sums, "Naddle-Setup-0.4.0.exe"),
            Some("0".repeat(64))
        );
        assert_eq!(expected_sha256(&sums, "Naddle-Setup-0.6.0.exe"), None);
        assert_eq!(expected_sha256(&sums, "Naddle-Setup-0.5.exe"), None);
    }

    #[test]
    fn only_https_is_fetched_except_a_local_test_server() {
        let address = web_address(
            "https://api.github.com/repos/masternazz/naddle/releases?per_page=30",
            false,
        )
        .unwrap();
        assert_eq!(
            address,
            WebAddress {
                secure: true,
                host: "api.github.com".into(),
                port: 443,
                path: "/repos/masternazz/naddle/releases?per_page=30".into(),
            }
        );
        assert_eq!(web_address("https://github.com", false).unwrap().path, "/");
        let local = web_address("http://localhost:8765/releases", true).unwrap();
        assert_eq!((local.secure, local.port), (false, 8765));
        assert!(web_address("http://127.0.0.1:8765/x", true).is_some());
        for bad in [
            "http://localhost:8765/releases",
            "http://github.com/x",
            "ftp://github.com/x",
            "https://user@github.com/x",
            "https://github.com:x/",
            "https:///x",
            "github.com/x",
        ] {
            assert_eq!(web_address(bad, false), None, "{bad}");
        }
        assert_eq!(web_address("http://example.com/x", true), None);
    }

    #[test]
    fn the_recorder_checks_once_a_day_and_announces_once() {
        let mut state = UpdateState::default();
        assert!(state.check_due(1_000));
        state.last_check = Some(1_000);
        assert!(!state.check_due(1_000 + CHECK_EVERY_SECONDS - 1));
        assert!(state.check_due(1_000 + CHECK_EVERY_SECONDS));
        assert!(state.check_due(999));
        assert!(state.announce("0.5.0"));
        assert!(!state.announce("0.5.0"));
        assert!(state.announce("0.5.1"));
        let path = std::env::temp_dir().join(format!("naddle-update-{}.json", std::process::id()));
        state.save(&path).unwrap();
        assert_eq!(UpdateState::load(&path), state);
        std::fs::write(&path, "not json").unwrap();
        assert_eq!(UpdateState::load(&path), UpdateState::default());
        std::fs::remove_file(&path).unwrap();
        assert_eq!(
            serde_json::from_str::<UpdateState>("{}").unwrap(),
            UpdateState::default()
        );
        let settings: UpdateSettings = serde_json::from_str("{}").unwrap();
        assert_eq!(settings, UpdateSettings::default());
        assert!(settings.check && settings.test_versions);
    }
}
