//! The Windows folder picker, for the clip folder's Browse button.

use std::path::{Path, PathBuf};
use windows::Win32::Foundation::HWND;
use windows::Win32::System::Com::{
    CLSCTX_INPROC_SERVER, COINIT_APARTMENTTHREADED, COINIT_DISABLE_OLE1DDE, CoCreateInstance,
    CoInitializeEx, CoTaskMemFree, CoUninitialize,
};
use windows::Win32::UI::Shell::{
    FOS_FORCEFILESYSTEM, FOS_PICKFOLDERS, FileOpenDialog, IFileOpenDialog, IShellItem,
    SHCreateItemFromParsingName, SIGDN_FILESYSPATH,
};
use windows::core::HSTRING;

/// Shows the folder picker over `owner`, opened at `start` when that folder exists. `None` when the person cancels
/// or Windows cannot show it. It runs on a thread of its own: the picker needs a single-threaded COM apartment, and
/// a pooled thread may already be in the multi-threaded one.
pub fn pick_folder(owner: isize, start: &Path) -> Option<PathBuf> {
    let start = start.to_path_buf();
    std::thread::spawn(move || {
        // SAFETY: this thread is ours; COM is set up for it here and torn down after the picker is gone.
        unsafe {
            CoInitializeEx(None, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)
                .ok()
                .ok()?;
            let chosen = show(owner, &start);
            CoUninitialize();
            chosen
        }
    })
    .join()
    .ok()
    .flatten()
}

/// Every COM object here is dropped before the caller uninitialises COM.
unsafe fn show(owner: isize, start: &Path) -> Option<PathBuf> {
    unsafe {
        let dialog: IFileOpenDialog =
            CoCreateInstance(&FileOpenDialog, None, CLSCTX_INPROC_SERVER).ok()?;
        dialog
            .SetOptions(dialog.GetOptions().ok()? | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)
            .ok()?;
        if let Ok(folder) =
            SHCreateItemFromParsingName::<_, _, IShellItem>(&HSTRING::from(start.as_os_str()), None)
        {
            let _ = dialog.SetFolder(&folder);
        }
        // Cancel comes back as an error.
        dialog.Show(Some(HWND(owner as *mut _))).ok()?;
        let name = dialog
            .GetResult()
            .ok()?
            .GetDisplayName(SIGDN_FILESYSPATH)
            .ok()?;
        let path = name.to_string().ok();
        CoTaskMemFree(Some(name.0 as *const _));
        path.map(PathBuf::from)
    }
}
