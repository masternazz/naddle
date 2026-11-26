//! Lists the H.264 encoders Windows reports. Listing one does not prove it can encode.

use crate::CapabilityError;
use windows::Win32::Media::MediaFoundation::{
    IMFActivate, MF_VERSION, MFMediaType_Video, MFSTARTUP_LITE, MFShutdown, MFStartup,
    MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG, MFT_ENUM_FLAG_ASYNCMFT, MFT_ENUM_FLAG_HARDWARE,
    MFT_ENUM_FLAG_SORTANDFILTER, MFT_ENUM_FLAG_SYNCMFT, MFT_FRIENDLY_NAME_Attribute,
    MFT_REGISTER_TYPE_INFO, MFTEnumEx, MFVideoFormat_H264,
};
use windows::Win32::System::Com::{COINIT_MULTITHREADED, CoInitializeEx, CoTaskMemFree};
use windows::core::PWSTR;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Encoder {
    pub name: String,
    pub hardware: bool,
}

struct Started;

impl Drop for Started {
    fn drop(&mut self) {
        // SAFETY: balances the successful MFStartup that created this guard.
        unsafe {
            let _ = MFShutdown();
        }
    }
}

pub fn h264_encoders() -> Result<Vec<Encoder>, CapabilityError> {
    // SAFETY: start-up calls with no pointers; the guard balances Media Foundation.
    let _started = unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_LITE)?;
        Started
    };
    let mut found = Vec::new();
    for (flags, hardware) in [
        (MFT_ENUM_FLAG_HARDWARE, true),
        (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT, false),
    ] {
        enumerate(flags | MFT_ENUM_FLAG_SORTANDFILTER, hardware, &mut found)?;
    }
    Ok(found)
}

fn enumerate(
    flags: MFT_ENUM_FLAG,
    hardware: bool,
    found: &mut Vec<Encoder>,
) -> Result<(), CapabilityError> {
    let output = MFT_REGISTER_TYPE_INFO {
        guidMajorType: MFMediaType_Video,
        guidSubtype: MFVideoFormat_H264,
    };
    let mut list: *mut Option<IMFActivate> = std::ptr::null_mut();
    let mut count = 0;
    // SAFETY: `output` outlives the call. On success Windows allocates `count` entries, each of
    // which is taken (releasing it on drop) before the array itself is freed.
    unsafe {
        MFTEnumEx(
            MFT_CATEGORY_VIDEO_ENCODER,
            flags,
            None,
            Some(&output),
            &mut list,
            &mut count,
        )?;
        for index in 0..count as usize {
            let Some(activate) = (*list.add(index)).take() else {
                continue;
            };
            let mut text = PWSTR::null();
            let mut length = 0;
            let name = if activate
                .GetAllocatedString(&MFT_FRIENDLY_NAME_Attribute, &mut text, &mut length)
                .is_ok()
            {
                let name = text.to_string().unwrap_or_default();
                CoTaskMemFree(Some(text.0.cast()));
                name
            } else {
                "unnamed encoder".into()
            };
            found.push(Encoder { name, hardware });
        }
        CoTaskMemFree(Some(list.cast()));
    }
    Ok(())
}
