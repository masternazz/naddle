//! Moves a file to the Recycle Bin and never deletes it for good.

use crate::CapabilityError;
use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use windows::Win32::Foundation::{E_ABORT, E_UNEXPECTED};
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance};
use windows::Win32::UI::Shell::{
    FOF_ALLOWUNDO, FOF_NOCONFIRMATION, FOF_NOERRORUI, FOF_SILENT, FileOperation, IFileOperation,
    IFileOperationProgressSink, IFileOperationProgressSink_Impl, IShellItem,
    SHCreateItemFromParsingName, TSF_DELETE_RECYCLE_IF_POSSIBLE,
};
use windows::core::{HRESULT, PCWSTR, Ref, implement};

/// Whether Windows says this delete goes to the Recycle Bin. Where it would delete for good (a
/// network drive, a file too big for the bin, a bin that is switched off) the answer is no.
fn goes_to_bin(flags: u32) -> bool {
    flags & TSF_DELETE_RECYCLE_IF_POSSIBLE.0 as u32 != 0
}

/// Watches the delete and stops it before it starts unless it is a recycle.
#[implement(IFileOperationProgressSink)]
struct Guard;

impl IFileOperationProgressSink_Impl for Guard_Impl {
    fn StartOperations(&self) -> windows::core::Result<()> {
        Ok(())
    }
    fn FinishOperations(&self, _: HRESULT) -> windows::core::Result<()> {
        Ok(())
    }
    fn PreRenameItem(&self, _: u32, _: Ref<IShellItem>, _: &PCWSTR) -> windows::core::Result<()> {
        Err(E_UNEXPECTED.into())
    }
    fn PostRenameItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: &PCWSTR,
        _: HRESULT,
        _: Ref<IShellItem>,
    ) -> windows::core::Result<()> {
        Ok(())
    }
    fn PreMoveItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: Ref<IShellItem>,
        _: &PCWSTR,
    ) -> windows::core::Result<()> {
        Err(E_UNEXPECTED.into())
    }
    fn PostMoveItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: Ref<IShellItem>,
        _: &PCWSTR,
        _: HRESULT,
        _: Ref<IShellItem>,
    ) -> windows::core::Result<()> {
        Ok(())
    }
    fn PreCopyItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: Ref<IShellItem>,
        _: &PCWSTR,
    ) -> windows::core::Result<()> {
        Err(E_UNEXPECTED.into())
    }
    fn PostCopyItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: Ref<IShellItem>,
        _: &PCWSTR,
        _: HRESULT,
        _: Ref<IShellItem>,
    ) -> windows::core::Result<()> {
        Ok(())
    }
    fn PreDeleteItem(&self, flags: u32, _: Ref<IShellItem>) -> windows::core::Result<()> {
        if goes_to_bin(flags) {
            Ok(())
        } else {
            Err(E_ABORT.into())
        }
    }
    fn PostDeleteItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: HRESULT,
        _: Ref<IShellItem>,
    ) -> windows::core::Result<()> {
        Ok(())
    }
    fn PreNewItem(&self, _: u32, _: Ref<IShellItem>, _: &PCWSTR) -> windows::core::Result<()> {
        Err(E_UNEXPECTED.into())
    }
    fn PostNewItem(
        &self,
        _: u32,
        _: Ref<IShellItem>,
        _: &PCWSTR,
        _: &PCWSTR,
        _: u32,
        _: HRESULT,
        _: Ref<IShellItem>,
    ) -> windows::core::Result<()> {
        Ok(())
    }
    fn UpdateProgress(&self, _: u32, _: u32) -> windows::core::Result<()> {
        Ok(())
    }
    fn ResetTimer(&self) -> windows::core::Result<()> {
        Ok(())
    }
    fn PauseTimer(&self) -> windows::core::Result<()> {
        Ok(())
    }
    fn ResumeTimer(&self) -> windows::core::Result<()> {
        Ok(())
    }
}

/// Moves `path` to the Recycle Bin. If Windows cannot recycle it, the file stays where it is and
/// this fails. No question is asked and no window opens.
pub fn recycle(path: &Path) -> Result<(), CapabilityError> {
    if !path.exists() {
        return Err(CapabilityError("the file is not there".into()));
    }
    crate::com::initialise()?;
    let wide: Vec<u16> = path.as_os_str().encode_wide().chain(Some(0)).collect();
    let sink: IFileOperationProgressSink = Guard.into();
    // SAFETY: `wide` is NUL-terminated and outlives the calls; every interface is used on this
    // thread only and released when it goes out of scope.
    unsafe {
        let operation: IFileOperation = CoCreateInstance(&FileOperation, None, CLSCTX_ALL)?;
        operation
            .SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT)?;
        let item: IShellItem = SHCreateItemFromParsingName(PCWSTR(wide.as_ptr()), None)?;
        operation.DeleteItem(&item, &sink)?;
        operation.PerformOperations()?;
        if operation.GetAnyOperationsAborted()?.as_bool() || path.exists() {
            return Err(CapabilityError(
                "Windows could not move it to the Recycle Bin".into(),
            ));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_a_recycle_is_let_through() {
        assert!(goes_to_bin(TSF_DELETE_RECYCLE_IF_POSSIBLE.0 as u32));
        assert!(goes_to_bin(
            0x1000 | TSF_DELETE_RECYCLE_IF_POSSIBLE.0 as u32
        ));
        assert!(!goes_to_bin(0));
        assert!(!goes_to_bin(0x1000));
    }

    #[test]
    fn a_missing_file_is_an_error_and_nothing_else_happens() {
        let gone = std::env::temp_dir().join("naddle-recycle-never-existed.mp4");
        assert!(recycle(&gone).is_err());
    }

    /// The only test that touches the real Recycle Bin: one file of a few bytes. Run on purpose
    /// (`cargo test -- --ignored a_small_file`), since each run leaves that file in the bin.
    #[test]
    #[ignore = "puts one tiny file in the real Recycle Bin"]
    fn a_small_file_goes_to_the_recycle_bin() {
        let path =
            std::env::temp_dir().join(format!("naddle-recycle-test-{}.tmp", std::process::id()));
        std::fs::write(&path, b"x").unwrap();
        let outcome = recycle(&path);
        // Whatever the answer, the file is never left half-handled.
        match outcome {
            Ok(()) => assert!(!path.exists()),
            Err(error) => {
                assert!(path.exists(), "failed ({error}) yet the file is gone");
                std::fs::remove_file(&path).unwrap();
                panic!("recycling a small temp file failed: {error}");
            }
        }
    }
}
