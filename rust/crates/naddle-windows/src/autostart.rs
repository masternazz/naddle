//! Whether the recorder starts when the user signs in: the `Naddle V3` value of the Run key, the
//! same one `scripts/setup/naddle.iss` writes, and Windows' own on/off switch for it (Task Manager's
//! Startup tab keeps it in `StartupApproved`).

use crate::CapabilityError;
use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use windows::Win32::Foundation::{
    ERROR_FILE_NOT_FOUND, ERROR_MORE_DATA, ERROR_SUCCESS, WIN32_ERROR,
};
use windows::Win32::System::Registry::{
    HKEY, HKEY_CURRENT_USER, KEY_READ, KEY_SET_VALUE, REG_BINARY, REG_OPTION_NON_VOLATILE, REG_SZ,
    RegCloseKey, RegCreateKeyExW, RegDeleteValueW, RegOpenKeyExW, RegQueryValueExW, RegSetValueExW,
};
use windows::core::{HSTRING, PCWSTR};

const VALUE: &str = "Naddle V3";
const RUN: &str = r"Software\Microsoft\Windows\CurrentVersion\Run";
const APPROVED: &str = r"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run";

/// Where the two keys are. Tests point them at a throwaway place.
struct Keys<'a> {
    run: &'a str,
    approved: &'a str,
}

const REAL: Keys = Keys {
    run: RUN,
    approved: APPROVED,
};

fn check(code: WIN32_ERROR) -> Result<(), CapabilityError> {
    if code == ERROR_SUCCESS {
        Ok(())
    } else {
        Err(CapabilityError(format!(
            "the Windows registry refused ({})",
            code.0
        )))
    }
}

/// A key opened under the current user, closed again when dropped.
struct Key(HKEY);

impl Key {
    fn open(path: &str, write: bool) -> Result<Option<Self>, CapabilityError> {
        let mut key = HKEY::default();
        let access = if write { KEY_SET_VALUE } else { KEY_READ };
        // SAFETY: the path is a NUL-terminated string that outlives the call; `key` is writable.
        let code = unsafe {
            RegOpenKeyExW(
                HKEY_CURRENT_USER,
                &HSTRING::from(path),
                None,
                access,
                &mut key,
            )
        };
        if code == ERROR_FILE_NOT_FOUND {
            return Ok(None);
        }
        check(code)?;
        Ok(Some(Self(key)))
    }

    fn create(path: &str) -> Result<Self, CapabilityError> {
        let mut key = HKEY::default();
        // SAFETY: as in `open`; the unused outputs are null.
        let code = unsafe {
            RegCreateKeyExW(
                HKEY_CURRENT_USER,
                &HSTRING::from(path),
                None,
                PCWSTR::null(),
                REG_OPTION_NON_VOLATILE,
                KEY_SET_VALUE,
                None,
                &mut key,
                None,
            )
        };
        check(code)?;
        Ok(Self(key))
    }

    /// The first byte of a value, or `None` when it is not there. A value longer than the
    /// buffer is there, but has no first byte to give.
    fn first_byte(&self, name: &str) -> Option<u8> {
        let mut bytes = [0u8; 256];
        let mut size = bytes.len() as u32;
        // SAFETY: the buffer holds `size` bytes, which the call does not exceed.
        let code = unsafe {
            RegQueryValueExW(
                self.0,
                &HSTRING::from(name),
                None,
                None,
                Some(bytes.as_mut_ptr()),
                Some(&mut size),
            )
        };
        (code == ERROR_SUCCESS || code == ERROR_MORE_DATA).then_some(bytes[0])
    }

    fn set(
        &self,
        name: &str,
        kind: windows::Win32::System::Registry::REG_VALUE_TYPE,
        data: &[u8],
    ) -> Result<(), CapabilityError> {
        // SAFETY: `data` is valid for its length during the call.
        check(unsafe { RegSetValueExW(self.0, &HSTRING::from(name), None, kind, Some(data)) })
    }

    fn remove(&self, name: &str) {
        // SAFETY: the name is a NUL-terminated string. A value that is not there is fine.
        let _ = unsafe { RegDeleteValueW(self.0, &HSTRING::from(name)) };
    }
}

impl Drop for Key {
    fn drop(&mut self) {
        // SAFETY: the key was opened by this value and is closed once.
        unsafe {
            let _ = RegCloseKey(self.0);
        }
    }
}

fn is_on(keys: &Keys) -> bool {
    let present = Key::open(keys.run, false)
        .ok()
        .flatten()
        .is_some_and(|run| run.first_byte(VALUE).is_some());
    if !present {
        return false;
    }
    // Windows keeps a switch: a first byte of 2 or 6 is on, an odd one is off. No entry is on.
    let switch = Key::open(keys.approved, false)
        .ok()
        .flatten()
        .and_then(|approved| approved.first_byte(VALUE));
    switch.is_none_or(|byte| byte & 1 == 0)
}

fn set(keys: &Keys, host: &Path, on: bool) -> Result<(), CapabilityError> {
    if !on {
        if let Some(run) = Key::open(keys.run, true)? {
            run.remove(VALUE);
        }
        return Ok(());
    }
    let command: Vec<u16> = std::ffi::OsString::from(format!("\"{}\"", host.display()))
        .encode_wide()
        .chain(Some(0))
        .collect();
    let bytes: Vec<u8> = command.iter().flat_map(|unit| unit.to_le_bytes()).collect();
    Key::create(keys.run)?.set(VALUE, REG_SZ, &bytes)?;
    // Turning it on here means the user asked for it, so an earlier "off" in Task Manager goes:
    // the entry is written as enabled (02 00 00 00 and eight zero bytes).
    let mut enabled = [0u8; 12];
    enabled[0] = 2;
    Key::create(keys.approved)?.set(VALUE, REG_BINARY, &enabled)
}

/// Whether Windows will start the recorder at sign-in.
pub fn starts_with_windows() -> bool {
    is_on(&REAL)
}

/// Makes the recorder at `host` start at sign-in, or stops it.
pub fn set_starts_with_windows(host: &Path, on: bool) -> Result<(), CapabilityError> {
    set(&REAL, host, on)
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows::Win32::System::Registry::RegDeleteTreeW;

    /// A throwaway place under the user's own hive, removed again afterwards.
    struct Scratch(String);

    impl Scratch {
        fn new() -> Self {
            Self(format!("Software\\NaddleTest-{}", std::process::id()))
        }

        fn keys(&self) -> (String, String) {
            (format!("{}\\Run", self.0), format!("{}\\Approved", self.0))
        }
    }

    impl Drop for Scratch {
        fn drop(&mut self) {
            // SAFETY: deletes only the test key created above.
            unsafe {
                let _ = RegDeleteTreeW(HKEY_CURRENT_USER, &HSTRING::from(self.0.as_str()));
            }
        }
    }

    #[test]
    fn it_follows_the_run_value_and_windows_own_switch() {
        let scratch = Scratch::new();
        let (run, approved) = scratch.keys();
        let keys = Keys {
            run: &run,
            approved: &approved,
        };
        let host = Path::new(r"C:\Naddle Test\naddle-host.exe");
        assert!(!is_on(&keys));
        set(&keys, host, true).unwrap();
        assert!(is_on(&keys));
        // The user switches it off in Task Manager: the value stays, the first byte turns odd.
        Key::create(&approved)
            .unwrap()
            .set(VALUE, REG_BINARY, &[3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0])
            .unwrap();
        assert!(!is_on(&keys));
        // Asking for it on again undoes that.
        set(&keys, host, true).unwrap();
        assert!(is_on(&keys));
        set(&keys, host, false).unwrap();
        assert!(!is_on(&keys));
        // Off when nothing was ever set is not an error either.
        set(&keys, host, false).unwrap();
        // The value is the path in quotes, so spaces in it are safe.
        set(
            &keys,
            Path::new(
                r"C:\A B
addle-host.exe",
            ),
            true,
        )
        .unwrap();
        let key = Key::open(&run, false).unwrap().unwrap();
        assert_eq!(key.first_byte(VALUE), Some(b'"'));
    }
}
