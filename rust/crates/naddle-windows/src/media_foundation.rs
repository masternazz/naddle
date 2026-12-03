//! Media Foundation start-up and the video encoders Windows reports.

use crate::CapabilityError;
use naddle_core::VideoCodec;
use windows::Win32::Media::MediaFoundation::{
    IMFActivate, MF_VERSION, MFMediaType_Video, MFSTARTUP_LITE, MFShutdown, MFStartup,
    MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG, MFT_ENUM_FLAG_ASYNCMFT, MFT_ENUM_FLAG_HARDWARE,
    MFT_ENUM_FLAG_SORTANDFILTER, MFT_ENUM_FLAG_SYNCMFT, MFT_FRIENDLY_NAME_Attribute,
    MFT_REGISTER_TYPE_INFO, MFTEnumEx,
};
use windows::Win32::System::Com::CoTaskMemFree;
use windows::core::PWSTR;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Encoder {
    pub name: String,
    pub hardware: bool,
}

/// Media Foundation stays started while this lives. Starts nest.
pub struct MediaFoundation(());

impl MediaFoundation {
    pub fn start() -> Result<Self, CapabilityError> {
        crate::com::initialise()?;
        // SAFETY: a start-up call with no pointers.
        unsafe {
            MFStartup(MF_VERSION, MFSTARTUP_LITE)?;
        }
        Ok(Self(()))
    }
}

impl Drop for MediaFoundation {
    fn drop(&mut self) {
        // SAFETY: balances the successful MFStartup that created this value.
        unsafe {
            let _ = MFShutdown();
        }
    }
}

/// Listing an encoder does not prove it can encode.
pub fn h264_encoders() -> Result<Vec<Encoder>, CapabilityError> {
    let _started = MediaFoundation::start()?;
    let mut found = Vec::new();
    for (flags, hardware) in [
        (MFT_ENUM_FLAG_HARDWARE, true),
        (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT, false),
    ] {
        for activate in enumerate(flags, VideoCodec::H264)? {
            let name = friendly_name(&activate);
            found.push(Encoder { name, hardware });
        }
    }
    Ok(found)
}

pub(crate) fn hardware_encoders(codec: VideoCodec) -> Result<Vec<IMFActivate>, CapabilityError> {
    enumerate(MFT_ENUM_FLAG_HARDWARE, codec)
}

pub(crate) fn software_h264() -> Result<Vec<IMFActivate>, CapabilityError> {
    enumerate(MFT_ENUM_FLAG_SYNCMFT, VideoCodec::H264)
}

pub(crate) fn friendly_name(activate: &IMFActivate) -> String {
    let mut text = PWSTR::null();
    let mut length = 0;
    // SAFETY: Windows allocates the string, which is copied once and freed.
    unsafe {
        if activate
            .GetAllocatedString(&MFT_FRIENDLY_NAME_Attribute, &mut text, &mut length)
            .is_err()
        {
            return "unnamed encoder".into();
        }
        let name = text.to_string().unwrap_or_default();
        CoTaskMemFree(Some(text.0.cast()));
        name
    }
}

fn enumerate(flags: MFT_ENUM_FLAG, codec: VideoCodec) -> Result<Vec<IMFActivate>, CapabilityError> {
    let output = MFT_REGISTER_TYPE_INFO {
        guidMajorType: MFMediaType_Video,
        guidSubtype: crate::encoder::subtype(codec),
    };
    let mut list: *mut Option<IMFActivate> = std::ptr::null_mut();
    let mut count = 0;
    // SAFETY: `output` outlives the call. On success Windows allocates `count` entries, each of
    // which is moved out before the array itself is freed.
    unsafe {
        MFTEnumEx(
            MFT_CATEGORY_VIDEO_ENCODER,
            flags | MFT_ENUM_FLAG_SORTANDFILTER,
            None,
            Some(&output),
            &mut list,
            &mut count,
        )?;
        let found = (0..count as usize)
            .filter_map(|index| (*list.add(index)).take())
            .collect();
        CoTaskMemFree(Some(list.cast()));
        Ok(found)
    }
}
