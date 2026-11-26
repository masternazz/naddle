//! Lists audio endpoints and their shared-mode format. No audio stream is opened.

use crate::CapabilityError;
use windows::Win32::Devices::FunctionDiscovery::PKEY_Device_FriendlyName;
use windows::Win32::Media::Audio::{
    DEVICE_STATE_ACTIVE, IAudioClient, IMMDevice, IMMDeviceEnumerator, MMDeviceEnumerator,
    eCapture, eRender,
};
use windows::Win32::System::Com::StructuredStorage::PropVariantToStringAlloc;
use windows::Win32::System::Com::{
    CLSCTX_ALL, COINIT_MULTITHREADED, CoCreateInstance, CoInitializeEx, CoTaskMemFree, STGM_READ,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Direction {
    Output,
    Input,
}

#[derive(Clone, Debug)]
pub struct Endpoint {
    pub name: String,
    pub direction: Direction,
    pub sample_rate: u32,
    pub channels: u16,
}

pub fn endpoints() -> Result<Vec<Endpoint>, CapabilityError> {
    // SAFETY: a repeated or conflicting initialisation is reported by the calls that follow.
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
    }
    // SAFETY: creating a system COM class with no aggregation.
    let enumerator: IMMDeviceEnumerator =
        unsafe { CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)? };
    let mut found = Vec::new();
    for (flow, direction) in [(eRender, Direction::Output), (eCapture, Direction::Input)] {
        // SAFETY: the collection and its indexes are used only within the reported count.
        unsafe {
            let devices = enumerator.EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE)?;
            for index in 0..devices.GetCount()? {
                found.push(describe(&devices.Item(index)?, direction)?);
            }
        }
    }
    Ok(found)
}

fn describe(device: &IMMDevice, direction: Direction) -> Result<Endpoint, CapabilityError> {
    // SAFETY: each allocation Windows returns here is read once and then freed.
    unsafe {
        let value = device
            .OpenPropertyStore(STGM_READ)?
            .GetValue(&PKEY_Device_FriendlyName)?;
        let text = PropVariantToStringAlloc(&value)?;
        let name = text.to_string().unwrap_or_default();
        CoTaskMemFree(Some(text.0.cast()));

        let client: IAudioClient = device.Activate(CLSCTX_ALL, None)?;
        let format = client.GetMixFormat()?;
        // WAVEFORMATEX is packed, so the fields are copied out unaligned.
        let sample_rate = (&raw const (*format).nSamplesPerSec).read_unaligned();
        let channels = (&raw const (*format).nChannels).read_unaligned();
        CoTaskMemFree(Some(format.cast()));
        Ok(Endpoint {
            name,
            direction,
            sample_rate,
            channels,
        })
    }
}
