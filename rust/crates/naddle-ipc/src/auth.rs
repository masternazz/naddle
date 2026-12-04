//! The per-user token that lets a client command the Host.

use std::fs;
use std::io::{self, Write};
use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use windows_sys::Win32::Foundation::{CloseHandle, HANDLE, LocalFree};
use windows_sys::Win32::Security::Authorization::{
    ConvertSidToStringSidW, ConvertStringSecurityDescriptorToSecurityDescriptorW, GetSecurityInfo,
    SDDL_REVISION_1, SE_KERNEL_OBJECT,
};
use windows_sys::Win32::Security::{
    DACL_SECURITY_INFORMATION, GetTokenInformation, OWNER_SECURITY_INFORMATION,
    PROTECTED_DACL_SECURITY_INFORMATION, PSECURITY_DESCRIPTOR, PSID, SetFileSecurityW, TOKEN_QUERY,
    TOKEN_USER, TokenUser,
};
use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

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

/// A security descriptor built from SDDL text, freed on drop.
pub(crate) struct Descriptor(PSECURITY_DESCRIPTOR);

impl Descriptor {
    pub(crate) fn from_sddl(sddl: &str) -> io::Result<Self> {
        let sddl = wide(sddl);
        let mut descriptor: PSECURITY_DESCRIPTOR = std::ptr::null_mut();
        // SAFETY: the string is NUL-terminated and outlives the call, which allocates the descriptor.
        let converted = unsafe {
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.as_ptr(),
                SDDL_REVISION_1,
                &mut descriptor,
                std::ptr::null_mut(),
            )
        };
        if converted == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(Self(descriptor))
    }

    pub(crate) fn as_ptr(&self) -> PSECURITY_DESCRIPTOR {
        self.0
    }
}

impl Drop for Descriptor {
    fn drop(&mut self) {
        // SAFETY: allocated by the conversion call and freed exactly once.
        unsafe { LocalFree(self.0) };
    }
}

/// Replaces the file's access list with full control for its owner and SYSTEM, without inheritance.
fn restrict_to_owner(path: &Path) -> io::Result<()> {
    let descriptor = Descriptor::from_sddl("D:P(A;;FA;;;OW)(A;;FA;;;SY)")?;
    let path = wide(path);
    // SAFETY: the path is NUL-terminated and the descriptor is only read.
    let applied = unsafe {
        SetFileSecurityW(
            path.as_ptr(),
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            descriptor.as_ptr(),
        )
    };
    if applied == 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}

/// Turns a SID into its `S-1-5-21-...` text. Frees nothing the caller owns.
pub(crate) fn sid_text(sid: PSID) -> io::Result<String> {
    let mut text: *mut u16 = std::ptr::null_mut();
    // SAFETY: `sid` is a valid SID; the text buffer is allocated by the call and freed below.
    unsafe {
        if ConvertSidToStringSidW(sid, &mut text) == 0 {
            return Err(io::Error::last_os_error());
        }
        let mut length = 0;
        while *text.add(length) != 0 {
            length += 1;
        }
        let result = String::from_utf16_lossy(std::slice::from_raw_parts(text, length));
        LocalFree(text.cast());
        Ok(result)
    }
}

/// The SID of the account this process runs as (not Administrators, even when elevated).
pub(crate) fn current_user_sid() -> io::Result<String> {
    // SAFETY: the pseudo handle needs no closing; the token handle is closed below; the buffer is
    // sized by the first call and `TOKEN_USER` is read from it while it is alive.
    unsafe {
        let mut token: HANDLE = std::ptr::null_mut();
        if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) == 0 {
            return Err(io::Error::last_os_error());
        }
        let mut size = 0;
        GetTokenInformation(token, TokenUser, std::ptr::null_mut(), 0, &mut size);
        let mut buffer = vec![0u64; (size as usize).div_ceil(8)];
        let result = if GetTokenInformation(
            token,
            TokenUser,
            buffer.as_mut_ptr().cast(),
            size,
            &mut size,
        ) == 0
        {
            Err(io::Error::last_os_error())
        } else {
            sid_text((*buffer.as_ptr().cast::<TOKEN_USER>()).User.Sid)
        };
        CloseHandle(token);
        result
    }
}

/// The SID of the object's owner, as text.
pub(crate) fn owner_sid_of(handle: HANDLE) -> io::Result<String> {
    let mut owner: PSID = std::ptr::null_mut();
    let mut descriptor: PSECURITY_DESCRIPTOR = std::ptr::null_mut();
    // SAFETY: the handle is open; the descriptor allocated by the call is freed after the SID text
    // (which points into it) has been copied.
    unsafe {
        let status = GetSecurityInfo(
            handle,
            SE_KERNEL_OBJECT,
            OWNER_SECURITY_INFORMATION,
            &mut owner,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            &mut descriptor,
        );
        if status != 0 {
            return Err(io::Error::from_raw_os_error(status as i32));
        }
        let result = sid_text(owner);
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
