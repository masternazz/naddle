use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;

/// Bytes available to this user on the drive that holds, or will hold, `path`.
pub fn free_bytes(path: &Path) -> Option<u64> {
    let existing = path.ancestors().find(|folder| folder.is_dir())?;
    let wide: Vec<u16> = existing.as_os_str().encode_wide().chain(Some(0)).collect();
    let mut available = 0;
    // SAFETY: `wide` is NUL-terminated, `available` is writable, and the unused outputs are null.
    let read = unsafe {
        GetDiskFreeSpaceExW(
            wide.as_ptr(),
            &mut available,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
        )
    };
    (read != 0).then_some(available)
}

#[cfg(test)]
mod tests {
    use super::free_bytes;

    #[test]
    fn reads_the_drive_even_before_the_clip_folder_exists() {
        let missing = std::env::temp_dir()
            .join("naddle-v3-not-created")
            .join("clips");
        assert!(free_bytes(&missing).is_some_and(|bytes| bytes > 0));
    }
}
