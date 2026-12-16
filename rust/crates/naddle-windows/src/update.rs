//! Asks GitHub for a newer Naddle and downloads its setup, over WinHTTP. Which release counts as
//! newer is decided in `naddle_core`. A request carries Windows' usual headers and
//! `User-Agent: Naddle/<version>`, nothing else.

use naddle_core::{
    Asset, RELEASES_URL, Release, SUMS_FILE, expected_sha256, newest_release, parse_releases,
    release_for, web_address,
};
use std::ffi::c_void;
use std::fs::File;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process::Command;
use windows_sys::Win32::Networking::WinHttp::{
    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_FLAG_SECURE, WINHTTP_OPTION_REDIRECT_POLICY,
    WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP, WINHTTP_QUERY_FLAG_NUMBER,
    WINHTTP_QUERY_STATUS_CODE, WinHttpCloseHandle, WinHttpConnect, WinHttpOpen, WinHttpOpenRequest,
    WinHttpQueryHeaders, WinHttpReadData, WinHttpReceiveResponse, WinHttpSendRequest,
    WinHttpSetOption, WinHttpSetTimeouts,
};
use windows_sys::Win32::Security::Cryptography::{
    BCRYPT_HASH_HANDLE, BCRYPT_SHA256_ALG_HANDLE, BCryptCreateHash, BCryptDestroyHash,
    BCryptFinishHash, BCryptHashData,
};

/// Replaces the releases URL, for tests against a local server. While it is set,
/// `http://localhost` and `http://127.0.0.1` are allowed as well as `https://`.
pub const UPDATE_URL_VARIABLE: &str = "NADDLE_UPDATE_URL";
/// What the setup is started with. `/REOPEN` makes it open Naddle again when it is done
/// (`scripts/setup/naddle.iss`).
pub const SETUP_ARGUMENTS: [&str; 4] = ["/SILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/REOPEN"];
/// GitHub's list is about 20 KB now; far more would be a broken answer.
const LIST_LIMIT: u64 = 8 << 20;
const SUMS_LIMIT: u64 = 64 << 10;

/// Where the releases are listed, and whether that is the local test server.
fn source() -> (String, bool) {
    match std::env::var(UPDATE_URL_VARIABLE) {
        Ok(url) if !url.trim().is_empty() => (url.trim().into(), true),
        _ => (RELEASES_URL.into(), false),
    }
}

fn other(text: impl Into<String>) -> io::Error {
    io::Error::other(text.into())
}

/// The newest release above `running` that the settings allow, or `None`.
pub fn find_update(running: &str, test_versions: bool) -> io::Result<Option<Release>> {
    let (url, test_server) = source();
    let releases = releases(&url, test_server, running)?;
    Ok(newest_release(&releases, running, test_versions).cloned())
}

fn releases(url: &str, test_server: bool, running: &str) -> io::Result<Vec<Release>> {
    let list = get_bytes(url, test_server, running, LIST_LIMIT)?;
    parse_releases(&String::from_utf8_lossy(&list)).map_err(other)
}

/// Downloads the setup of Naddle `wanted`, and each of the named `addons`, into one new folder
/// under `%TEMP%` and gives the setup's path. Each is kept only if its size is the one GitHub lists
/// and its SHA-256 is the one in the release's `SHA256SUMS.txt`; one missing or bad fails the
/// whole download. `progress` goes from 0 to 1 for the setup.
pub fn download_setup(
    running: &str,
    wanted: &str,
    addons: &[&str],
    progress: &dyn Fn(f32),
) -> io::Result<PathBuf> {
    let (url, test_server) = source();
    download_from(&url, test_server, running, wanted, addons, progress)
}

/// Downloads the add-on `name` of the release of the running version into a new folder under
/// `%TEMP%` and gives its path, checked as the setup is.
pub fn download_addon(running: &str, name: &str, progress: &dyn Fn(f32)) -> io::Result<PathBuf> {
    let (url, test_server) = source();
    addon_from(&url, test_server, running, name, progress)
}

fn download_from(
    url: &str,
    test_server: bool,
    running: &str,
    wanted: &str,
    addons: &[&str],
    progress: &dyn Fn(f32),
) -> io::Result<PathBuf> {
    let releases = releases(url, test_server, running)?;
    let release = releases
        .iter()
        .find(|release| !release.draft && release.version_text() == wanted)
        .ok_or_else(|| other(format!("Naddle {wanted} is no longer listed on GitHub.")))?;
    let setup = release
        .setup()
        .ok_or_else(|| other(format!("Naddle {wanted} has no setup to download.")))?;
    let sums = checked_sums(release, &format!("Naddle {wanted}"), test_server, running)?;
    let folder = fresh_folder()?;
    let fetched = (|| {
        let path = fetch_checked(setup, &sums, &folder, test_server, running, progress)?;
        for name in addons {
            let asset = release
                .asset(name)
                .ok_or_else(|| other(format!("Naddle {wanted} has no {name} to download.")))?;
            fetch_checked(asset, &sums, &folder, test_server, running, &|_| {})?;
        }
        Ok(path)
    })();
    fetched.inspect_err(|_| {
        let _ = std::fs::remove_dir_all(&folder);
    })
}

fn addon_from(
    url: &str,
    test_server: bool,
    running: &str,
    name: &str,
    progress: &dyn Fn(f32),
) -> io::Result<PathBuf> {
    let releases = releases(url, test_server, running)?;
    let release = release_for(&releases, running).ok_or_else(|| {
        other(format!(
            "No release of Naddle {running} is listed on GitHub."
        ))
    })?;
    let asset = release
        .asset(name)
        .ok_or_else(|| other(format!("Naddle {running} has no {name} to download.")))?;
    let sums = checked_sums(release, &format!("Naddle {running}"), test_server, running)?;
    let folder = fresh_folder()?;
    fetch_checked(asset, &sums, &folder, test_server, running, progress).inspect_err(|_| {
        let _ = std::fs::remove_dir_all(&folder);
    })
}

/// The text of the release's `SHA256SUMS.txt`.
fn checked_sums(
    release: &Release,
    label: &str,
    test_server: bool,
    running: &str,
) -> io::Result<String> {
    let sums = release.sums().ok_or_else(|| {
        other(format!(
            "{label} has no {SUMS_FILE}, so the download cannot be checked."
        ))
    })?;
    let sums = get_bytes(&sums.browser_download_url, test_server, running, SUMS_LIMIT)?;
    Ok(String::from_utf8_lossy(&sums).into_owned())
}

/// Downloads `asset` into `folder`, kept only if its size and its line in `sums` match.
fn fetch_checked(
    asset: &Asset,
    sums: &str,
    folder: &Path,
    test_server: bool,
    running: &str,
    progress: &dyn Fn(f32),
) -> io::Result<PathBuf> {
    let plain_name = asset
        .name
        .chars()
        .all(|c| c.is_ascii_alphanumeric() || "._-+".contains(c));
    if !plain_name {
        return Err(other("The download has an unexpected file name."));
    }
    let expected = expected_sha256(sums, &asset.name)
        .ok_or_else(|| other(format!("{SUMS_FILE} has no line for {}.", asset.name)))?;
    let path = folder.join(&asset.name);
    let mut file = File::create_new(&path)?;
    let mut hash = Sha256::new()?;
    let mut done = 0u64;
    get(
        &asset.browser_download_url,
        test_server,
        running,
        &mut |chunk| {
            done += chunk.len() as u64;
            if done > asset.size {
                return Err(other("The download is larger than GitHub says it is."));
            }
            hash.update(chunk)?;
            file.write_all(chunk)?;
            progress(done as f32 / asset.size.max(1) as f32);
            Ok(())
        },
    )?;
    if done != asset.size {
        return Err(other("The download is incomplete."));
    }
    if hash.finish()? != expected {
        return Err(other(
            "The download does not match its checksum on GitHub. Nothing was installed.",
        ));
    }
    Ok(path)
}

/// A folder that did not exist before, so nothing else can have put a file there.
fn fresh_folder() -> io::Result<PathBuf> {
    let base = std::env::temp_dir();
    for attempt in 0..100u32 {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |time| time.subsec_nanos());
        let folder = base.join(format!(
            "naddle-update-{}-{nanos}-{attempt}",
            std::process::id()
        ));
        match std::fs::create_dir(&folder) {
            Ok(()) => return Ok(folder),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
    }
    Err(other("No new folder could be made for the download."))
}

/// Starts the setup without waiting for it. It closes the running Naddle itself and opens it again
/// when it is done.
pub fn start_setup(setup: &Path) -> io::Result<()> {
    Command::new(setup).args(SETUP_ARGUMENTS).spawn().map(drop)
}

fn get_bytes(url: &str, test_server: bool, running: &str, limit: u64) -> io::Result<Vec<u8>> {
    let mut body = Vec::new();
    get(url, test_server, running, &mut |chunk| {
        if (body.len() + chunk.len()) as u64 > limit {
            return Err(other("The server's answer is too large."));
        }
        body.extend_from_slice(chunk);
        Ok(())
    })?;
    Ok(body)
}

/// A WinHTTP handle, closed when dropped.
struct Handle(*mut c_void);

impl Handle {
    fn new(handle: *mut c_void, what: &str) -> io::Result<Self> {
        if handle.is_null() {
            Err(failed(what))
        } else {
            Ok(Self(handle))
        }
    }
}

impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: the handle came from WinHTTP and is closed once; children are dropped first.
        unsafe { WinHttpCloseHandle(self.0) };
    }
}

/// WinHTTP's own error numbers have no text in Windows' message table.
fn failed(what: &str) -> io::Error {
    let code = io::Error::last_os_error().raw_os_error().unwrap_or(0);
    other(format!("{what} (error {code})"))
}

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(Some(0)).collect()
}

/// GETs `url` and hands its body to `sink` piece by piece. Follows redirects, but never from
/// https to http. Anything but 200 is an error.
fn get(
    url: &str,
    test_server: bool,
    running: &str,
    sink: &mut dyn FnMut(&[u8]) -> io::Result<()>,
) -> io::Result<()> {
    let address = web_address(url, test_server)
        .ok_or_else(|| other(format!("Naddle fetches only https addresses, not {url}")))?;
    let agent = wide(&format!("Naddle/{running}"));
    let (host, path, verb) = (wide(&address.host), wide(&address.path), wide("GET"));
    let flags = if address.secure {
        WINHTTP_FLAG_SECURE
    } else {
        0
    };
    let policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    // SAFETY: every string is NUL-terminated and outlives the calls that read it; each handle is
    // checked before use and closed by `Handle` in reverse order of opening; the buffers passed
    // have the sizes given with them.
    unsafe {
        let session = Handle::new(
            WinHttpOpen(
                agent.as_ptr(),
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                std::ptr::null(),
                std::ptr::null(),
                0,
            ),
            "WinHTTP could not start",
        )?;
        WinHttpSetTimeouts(session.0, 15_000, 15_000, 15_000, 30_000);
        let connection = Handle::new(
            WinHttpConnect(session.0, host.as_ptr(), address.port, 0),
            "Could not reach the server",
        )?;
        let request = Handle::new(
            WinHttpOpenRequest(
                connection.0,
                verb.as_ptr(),
                path.as_ptr(),
                std::ptr::null(),
                std::ptr::null(),
                std::ptr::null(),
                flags,
            ),
            "Could not reach the server",
        )?;
        WinHttpSetOption(
            request.0,
            WINHTTP_OPTION_REDIRECT_POLICY,
            (&raw const policy).cast(),
            size_of::<u32>() as u32,
        );
        if WinHttpSendRequest(request.0, std::ptr::null(), 0, std::ptr::null(), 0, 0, 0) == 0
            || WinHttpReceiveResponse(request.0, std::ptr::null_mut()) == 0
        {
            return Err(failed("Could not reach the server"));
        }
        let mut status = 0u32;
        let mut size = size_of::<u32>() as u32;
        let asked = WinHttpQueryHeaders(
            request.0,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            std::ptr::null(),
            (&raw mut status).cast(),
            &mut size,
            std::ptr::null_mut(),
        );
        if asked == 0 {
            return Err(failed("The server's answer was unreadable"));
        }
        if status != 200 {
            return Err(other(format!("The server answered {status} for {url}")));
        }
        let mut buffer = vec![0u8; 64 * 1024];
        loop {
            let mut read = 0u32;
            if WinHttpReadData(
                request.0,
                buffer.as_mut_ptr().cast(),
                buffer.len() as u32,
                &mut read,
            ) == 0
            {
                return Err(failed("The download broke off"));
            }
            if read == 0 {
                return Ok(());
            }
            sink(&buffer[..read as usize])?;
        }
    }
}

/// SHA-256 by Windows (CNG).
struct Sha256(BCRYPT_HASH_HANDLE);

fn checked(status: i32) -> io::Result<()> {
    if status >= 0 {
        Ok(())
    } else {
        Err(other(format!(
            "Windows could not compute the checksum ({status:#x})"
        )))
    }
}

impl Sha256 {
    fn new() -> io::Result<Self> {
        let mut hash = std::ptr::null_mut();
        // SAFETY: the SHA-256 pseudo-handle needs no opening; Windows keeps the hash object itself.
        checked(unsafe {
            BCryptCreateHash(
                BCRYPT_SHA256_ALG_HANDLE,
                &mut hash,
                std::ptr::null_mut(),
                0,
                std::ptr::null(),
                0,
                0,
            )
        })?;
        Ok(Self(hash))
    }

    fn update(&mut self, data: &[u8]) -> io::Result<()> {
        let length = u32::try_from(data.len()).map_err(|_| other("A piece is too large."))?;
        // SAFETY: reads `length` bytes of `data`.
        checked(unsafe { BCryptHashData(self.0, data.as_ptr(), length, 0) })
    }

    /// Lowercase hex.
    fn finish(self) -> io::Result<String> {
        let mut digest = [0u8; 32];
        // SAFETY: writes 32 bytes, the size of a SHA-256.
        checked(unsafe { BCryptFinishHash(self.0, digest.as_mut_ptr(), 32, 0) })?;
        Ok(digest.iter().map(|byte| format!("{byte:02x}")).collect())
    }
}

impl Drop for Sha256 {
    fn drop(&mut self) {
        // SAFETY: the handle came from BCryptCreateHash and is destroyed once.
        unsafe { BCryptDestroyHash(self.0) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{BufRead, BufReader};
    use std::net::TcpListener;
    use std::sync::{Arc, Mutex};

    fn sha256(data: &[u8]) -> String {
        let mut hash = Sha256::new().unwrap();
        hash.update(data).unwrap();
        hash.finish().unwrap()
    }

    #[test]
    fn windows_computes_sha256() {
        assert_eq!(
            sha256(b"abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
        assert_eq!(
            sha256(b""),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        );
    }

    type Files = Vec<(String, Vec<u8>)>;

    /// A web server on 127.0.0.1 for `requests` requests. `files` gets the server's address and
    /// gives what it serves, by path. Each request is noted as its path and User-Agent.
    fn serve(
        requests: usize,
        files: impl FnOnce(&str) -> Files,
    ) -> (String, Arc<Mutex<Vec<String>>>) {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let base = format!("http://127.0.0.1:{}", listener.local_addr().unwrap().port());
        let files = files(&base);
        let seen = Arc::new(Mutex::new(Vec::new()));
        let log = seen.clone();
        std::thread::spawn(move || {
            for stream in listener.incoming().take(requests) {
                let mut stream = stream.unwrap();
                let mut reader = BufReader::new(stream.try_clone().unwrap());
                let (mut path, mut agent) = (String::new(), String::new());
                loop {
                    let mut line = String::new();
                    reader.read_line(&mut line).unwrap();
                    if line.trim().is_empty() {
                        break;
                    }
                    if path.is_empty() {
                        path = line.split(' ').nth(1).unwrap_or("").into();
                    } else if let Some(value) = line.strip_prefix("User-Agent: ") {
                        agent = value.trim().into();
                    }
                }
                log.lock().unwrap().push(format!("{path} {agent}"));
                let body = files
                    .iter()
                    .find(|(name, _)| *name == path)
                    .map(|f| &f.1[..]);
                let head = match body {
                    Some(body) => format!("200 OK\r\nContent-Length: {}", body.len()),
                    None => "404 Not Found\r\nContent-Length: 0".into(),
                };
                let head = format!("HTTP/1.1 {head}\r\nConnection: close\r\n\r\n");
                stream.write_all(head.as_bytes()).unwrap();
                stream.write_all(body.unwrap_or_default()).unwrap();
            }
        });
        (base, seen)
    }

    fn release_list(base: &str, setup_size: usize) -> Vec<u8> {
        format!(
            r#"[{{"tag_name":"v0.9.0-alpha.1","draft":false,"prerelease":true,"body":"notes",
            "assets":[{{"name":"Naddle-Setup-0.9.0.exe","size":{setup_size},"browser_download_url":"{base}/setup"}},
            {{"name":"SHA256SUMS.txt","size":10,"browser_download_url":"{base}/sums"}}]}}]"#
        )
        .into_bytes()
    }

    #[test]
    fn the_setup_is_kept_only_when_its_size_and_checksum_match() {
        let setup = b"pretend setup".to_vec();
        let line = |data: &[u8]| format!("{}  Naddle-Setup-0.9.0.exe\n", sha256(data));
        let cases = [
            (line(&setup), setup.len(), None),
            (line(b"other"), setup.len(), Some("checksum")),
            (line(&setup), setup.len() + 1, Some("incomplete")),
            (line(&setup), setup.len() - 1, Some("larger")),
            (String::new(), setup.len(), Some("no line")),
        ];
        for (sums, size, problem) in cases {
            let (base, seen) = serve(3, |base| {
                vec![
                    ("/releases".into(), release_list(base, size)),
                    ("/sums".into(), sums.into_bytes()),
                    ("/setup".into(), setup.clone()),
                ]
            });
            let steps = Mutex::new(Vec::new());
            let result = download_from(
                &format!("{base}/releases"),
                true,
                "0.5.0",
                "0.9.0-alpha.1",
                &[],
                &|done| steps.lock().unwrap().push(done),
            );
            match (result, problem) {
                (Ok(path), None) => {
                    assert_eq!(std::fs::read(&path).unwrap(), setup);
                    assert_eq!(steps.lock().unwrap().last(), Some(&1.0));
                    std::fs::remove_dir_all(path.parent().unwrap()).unwrap();
                }
                (Err(error), Some(problem)) => {
                    assert!(error.to_string().contains(problem), "{error}");
                }
                (result, _) => panic!("{problem:?}: {result:?}"),
            }
            assert_eq!(seen.lock().unwrap()[0], "/releases Naddle/0.5.0");
        }
    }

    fn addon_list(base: &str, tag: &str, size: usize) -> Vec<u8> {
        format!(
            r#"[{{"tag_name":"{tag}","draft":false,"prerelease":true,"body":"",
            "assets":[{{"name":"naddle-voice.exe","size":{size},"browser_download_url":"{base}/voice"}},
            {{"name":"SHA256SUMS.txt","size":10,"browser_download_url":"{base}/sums"}}]}}]"#
        )
        .into_bytes()
    }

    #[test]
    fn an_addon_comes_only_from_the_release_of_the_running_version_and_must_match() {
        let voice = b"pretend voice".to_vec();
        let good = format!("{}  naddle-voice.exe\n", sha256(&voice));
        let bad = format!("{}  naddle-voice.exe\n", sha256(b"other"));
        let cases = [
            ("v0.10.0-alpha.1", good.clone(), None),
            ("v0.10.0-alpha.1", bad, Some("checksum")),
            ("v0.11.0-alpha.1", good, Some("0.10.0")),
        ];
        for (tag, sums, problem) in cases {
            let requests = if problem == Some("0.10.0") { 1 } else { 3 };
            let (base, _) = serve(requests, |base| {
                vec![
                    ("/releases".into(), addon_list(base, tag, voice.len())),
                    ("/sums".into(), sums.into_bytes()),
                    ("/voice".into(), voice.clone()),
                ]
            });
            let result = addon_from(
                &format!("{base}/releases"),
                true,
                "0.10.0",
                "naddle-voice.exe",
                &|_| {},
            );
            match (result, problem) {
                (Ok(path), None) => {
                    assert_eq!(std::fs::read(&path).unwrap(), voice);
                    assert_eq!(path.file_name().unwrap(), "naddle-voice.exe");
                    std::fs::remove_dir_all(path.parent().unwrap()).unwrap();
                }
                (Err(error), Some(problem)) => {
                    assert!(error.to_string().contains(problem), "{error}");
                }
                (result, _) => panic!("{problem:?}: {result:?}"),
            }
        }
    }

    #[test]
    fn the_setup_folder_also_gets_the_installed_addons() {
        let setup = b"pretend setup".to_vec();
        let voice = b"pretend voice".to_vec();
        let sums = format!(
            "{}  Naddle-Setup-0.9.0.exe\n{}  naddle-voice.exe\n",
            sha256(&setup),
            sha256(&voice)
        );
        let (base, _) = serve(4, |base| {
            let mut list = String::from_utf8(release_list(base, setup.len())).unwrap();
            list = list.replace(
                r#"{"name":"SHA256SUMS.txt""#,
                &format!(
                    r#"{{"name":"naddle-voice.exe","size":{},"browser_download_url":"{base}/voice"}},{{"name":"SHA256SUMS.txt""#,
                    voice.len()
                ),
            );
            vec![
                ("/releases".into(), list.into_bytes()),
                ("/sums".into(), sums.into_bytes()),
                ("/setup".into(), setup.clone()),
                ("/voice".into(), voice.clone()),
            ]
        });
        let path = download_from(
            &format!("{base}/releases"),
            true,
            "0.5.0",
            "0.9.0-alpha.1",
            &["naddle-voice.exe"],
            &|_| {},
        )
        .unwrap();
        let folder = path.parent().unwrap().to_path_buf();
        assert_eq!(
            std::fs::read(folder.join("naddle-voice.exe")).unwrap(),
            voice
        );
        std::fs::remove_dir_all(folder).unwrap();
    }

    #[test]
    fn plain_http_needs_the_test_server_and_errors_are_reported() {
        let (base, _) = serve(1, |_| Vec::new());
        let error = get_bytes(&format!("{base}/x"), false, "0.5.0", 100).unwrap_err();
        assert!(error.to_string().contains("only https"), "{error}");
        let error = get_bytes(&format!("{base}/missing"), true, "0.5.0", 100).unwrap_err();
        assert!(error.to_string().contains("404"), "{error}");
        let (base, _) = serve(1, |_| vec![("/big".into(), vec![0; 200])]);
        let error = get_bytes(&format!("{base}/big"), true, "0.5.0", 100).unwrap_err();
        assert!(error.to_string().contains("too large"), "{error}");
    }

    /// Asks the real GitHub. `cargo test -p naddle-windows -- --ignored real_github`
    #[test]
    #[ignore = "needs the internet"]
    fn real_github() {
        let releases = releases(RELEASES_URL, false, "0.0.1").unwrap();
        assert!(!releases.is_empty());
        println!(
            "{:?}",
            find_update("0.0.1", true).unwrap().map(|r| r.tag_name)
        );
    }
}
