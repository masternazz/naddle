//! The per-user token that lets a client command the Host.

use std::fs;
use std::io::{self, Write};
use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use windows_sys::Win32::Foundation::LocalFree;
use windows_sys::Win32::Security::Authorization::{
    ConvertStringSecurityDescriptorToSecurityDescriptorW, SDDL_REVISION_1,
};
use windows_sys::Win32::Security::{
    DACL_SECURITY_INFORMATION, PROTECTED_DACL_SECURITY_INFORMATION, PSECURITY_DESCRIPTOR,
    SetFileSecurityW,
};

const TOKEN_LENGTH: usize = 64;

/// Reads the token at `path`, creating a random one readable only by its owner if none exists.
pub fn load_or_create_token(path: &Path) -> io::Result<String> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)?;
    }
    match fs::File::create_new(path) {
        Ok(mut file) => {
            // Restricted while still empty, so the secret is never briefly readable by others.
            let written = restrict_to_owner(path).and_then(|()| {
                let mut bytes = [0u8; TOKEN_LENGTH / 2];
                getrandom::fill(&mut bytes).map_err(|e| io::Error::other(e.to_string()))?;
                let token: String = bytes.iter().map(|b| format!("{b:02x}")).collect();
                file.write_all(token.as_bytes())?;
                file.sync_all()?;
                Ok(token)
            });
            if written.is_err() {
                drop(file);
                let _ = fs::remove_file(path);
            }
            written
        }
        Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {
            let token = fs::read_to_string(path)?;
            if token.len() == TOKEN_LENGTH && token.bytes().all(|b| b.is_ascii_hexdigit()) {
                Ok(token)
            } else {
                Err(io::Error::new(
                    io::ErrorKind::InvalidData,
                    "the Host token file is damaged",
                ))
            }
        }
        Err(error) => Err(error),
    }
}

fn wide(text: impl AsRef<std::ffi::OsStr>) -> Vec<u16> {
    text.as_ref().encode_wide().chain(Some(0)).collect()
}

/// Replaces the file's access list with full control for its owner and SYSTEM, without inheritance.
fn restrict_to_owner(path: &Path) -> io::Result<()> {
    let sddl = wide("D:P(A;;FA;;;OW)(A;;FA;;;SY)");
    let path = wide(path);
    let mut descriptor: PSECURITY_DESCRIPTOR = std::ptr::null_mut();
    // SAFETY: both strings are NUL-terminated and outlive the calls. The descriptor is allocated
    // by the first call, only read by the second, and freed exactly once.
    unsafe {
        if ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.as_ptr(),
            SDDL_REVISION_1,
            &mut descriptor,
            std::ptr::null_mut(),
        ) == 0
        {
            return Err(io::Error::last_os_error());
        }
        let applied = SetFileSecurityW(
            path.as_ptr(),
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            descriptor,
        );
        let result = if applied == 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(())
        };
        LocalFree(descriptor);
        result
    }
}

/// Compares without returning early, so response timing does not reveal a matching prefix.
pub(crate) fn tokens_match(expected: &str, offered: &str) -> bool {
    expected.len() == offered.len()
        && expected
            .bytes()
            .zip(offered.bytes())
            .fold(0, |difference, (a, b)| difference | (a ^ b))
            == 0
}
