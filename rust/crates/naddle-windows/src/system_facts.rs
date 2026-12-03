//! The PC facts behind "Recommended for this PC".

use crate::{CapabilityError, capture, media_foundation};
use naddle_core::PcFacts;
use windows::Win32::Graphics::Dxgi::{
    CreateDXGIFactory1, DXGI_ADAPTER_FLAG_SOFTWARE, DXGI_ERROR_NOT_FOUND, IDXGIFactory1,
};
use windows::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};

/// Installed physical memory in bytes.
pub fn installed_memory() -> Result<u64, CapabilityError> {
    let mut memory = MEMORYSTATUSEX {
        dwLength: std::mem::size_of::<MEMORYSTATUSEX>() as u32,
        ..Default::default()
    };
    // SAFETY: the structure is initialised with its own size, as the call requires.
    unsafe { GlobalMemoryStatusEx(&mut memory)? };
    Ok(memory.ullTotalPhys)
}

pub fn read() -> Result<PcFacts, CapabilityError> {
    let displays = capture::displays()?;
    // With no display listed, assume the common 1080p so the recommendation stays modest.
    let display_height = displays
        .iter()
        .find(|display| display.primary)
        .or(displays.first())
        .map_or(1080, |display| display.height);
    Ok(PcFacts {
        memory_bytes: installed_memory()?,
        hardware_encoder: media_foundation::h264_encoders()?
            .iter()
            .any(|encoder| encoder.hardware),
        dedicated_video_memory_bytes: dedicated_video_memory()?,
        display_height,
    })
}

/// The largest video memory of any real graphics card; software adapters are skipped.
fn dedicated_video_memory() -> Result<u64, CapabilityError> {
    // SAFETY: no pointers are passed in.
    let factory: IDXGIFactory1 = unsafe { CreateDXGIFactory1()? };
    let mut largest = 0;
    for index in 0.. {
        // SAFETY: an index past the last adapter fails with DXGI_ERROR_NOT_FOUND, which ends the loop.
        let adapter = match unsafe { factory.EnumAdapters1(index) } {
            Ok(adapter) => adapter,
            Err(error) if error.code() == DXGI_ERROR_NOT_FOUND => break,
            Err(error) => return Err(error.into()),
        };
        // SAFETY: the adapter is valid for the duration of this call.
        let desc = unsafe { adapter.GetDesc1()? };
        if desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32 == 0 {
            largest = largest.max(desc.DedicatedVideoMemory as u64);
        }
    }
    Ok(largest)
}
