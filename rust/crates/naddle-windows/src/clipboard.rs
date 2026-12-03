//! Puts clip files on the clipboard the way Explorer does, so Ctrl+V pastes them as files.

use crate::CapabilityError;
use std::os::windows::ffi::OsStrExt;
use std::path::PathBuf;
use windows::Win32::Foundation::{GlobalFree, HANDLE, HGLOBAL};
use windows::Win32::System::DataExchange::{
    CloseClipboard, EmptyClipboard, OpenClipboard, RegisterClipboardFormatW, SetClipboardData,
};
use windows::Win32::System::Memory::{GMEM_MOVEABLE, GlobalAlloc, GlobalLock, GlobalUnlock};
use windows::core::w;

const CF_HDROP: u32 = 15;
const DROPEFFECT_COPY: u32 = 1;

/// The bytes of a DROPFILES structure followed by the paths as wide strings. Pure, so the layout
/// is tested without touching the clipboard.
pub fn drop_files_bytes(paths: &[PathBuf]) -> Vec<u8> {
    const HEADER: u32 = 20;
    let mut bytes = Vec::new();
    bytes.extend_from_slice(&HEADER.to_le_bytes()); // offset of the first path
    bytes.extend_from_slice(&0i32.to_le_bytes()); // drop point x
    bytes.extend_from_slice(&0i32.to_le_bytes()); // drop point y
    bytes.extend_from_slice(&0i32.to_le_bytes()); // not in non-client area
    bytes.extend_from_slice(&1i32.to_le_bytes()); // paths are wide strings
    for path in paths {
        for unit in path.as_os_str().encode_wide() {
            bytes.extend_from_slice(&unit.to_le_bytes());
        }
        bytes.extend_from_slice(&[0, 0]);
    }
    bytes.extend_from_slice(&[0, 0]); // the list ends with an empty string
    bytes
}

/// Copies the files to the clipboard as a copy operation.
pub fn copy_files(paths: &[PathBuf]) -> Result<(), CapabilityError> {
    if paths.is_empty() {
        return Err(CapabilityError("there is nothing to copy".into()));
    }
    let files = global_with(&drop_files_bytes(paths))?;
    let effect = match global_with(&DROPEFFECT_COPY.to_le_bytes()) {
        Ok(effect) => effect,
        Err(error) => {
            // SAFETY: the handle was allocated above and never given to the clipboard.
            unsafe {
                let _ = GlobalFree(Some(files));
            }
            return Err(error);
        }
    };
    // SAFETY: the clipboard is opened and closed on this thread; each memory block is handed to
    // the clipboard only after a successful call, and freed here when it is not.
    unsafe {
        let format = RegisterClipboardFormatW(w!("Preferred DropEffect"));
        if let Err(error) = OpenClipboard(None) {
            let _ = GlobalFree(Some(files));
            let _ = GlobalFree(Some(effect));
            return Err(error.into());
        }
        let result: windows::core::Result<()> = (|| {
            EmptyClipboard()?;
            SetClipboardData(CF_HDROP, Some(HANDLE(files.0)))?;
            SetClipboardData(format, Some(HANDLE(effect.0)))?;
            Ok(())
        })();
        let _ = CloseClipboard();
        result.map_err(Into::into)
    }
}

fn global_with(bytes: &[u8]) -> Result<HGLOBAL, CapabilityError> {
    // SAFETY: the block is sized for `bytes` and filled before it is unlocked.
    unsafe {
        let memory = GlobalAlloc(GMEM_MOVEABLE, bytes.len())?;
        let target = GlobalLock(memory);
        if target.is_null() {
            let _ = GlobalFree(Some(memory));
            return Err(CapabilityError(
                "Windows could not lock memory for the clipboard".into(),
            ));
        }
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), target.cast::<u8>(), bytes.len());
        let _ = GlobalUnlock(memory);
        Ok(memory)
    }
}

#[cfg(test)]
mod tests {
    use super::drop_files_bytes;
    use std::path::PathBuf;

    #[test]
    fn the_drop_list_is_a_dropfiles_header_then_wide_paths() {
        let bytes = drop_files_bytes(&[PathBuf::from(r"C:\a.mp4")]);
        let word = |at: usize| u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap());
        assert_eq!(word(0), 20, "paths start after the 20-byte header");
        assert_eq!(word(16), 1, "paths are wide");
        let wide: Vec<u16> = bytes[20..]
            .chunks(2)
            .map(|pair| u16::from_le_bytes([pair[0], pair[1]]))
            .collect();
        let text: String = String::from_utf16(&wide[..wide.len() - 2]).unwrap();
        assert_eq!(text, r"C:\a.mp4");
        assert_eq!(
            &wide[wide.len() - 2..],
            &[0, 0],
            "the list ends with an empty string"
        );
    }
}
