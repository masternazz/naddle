//! Lists audio endpoints and their shared-mode format. No audio stream is opened.

use crate::CapabilityError;
use windows::Win32::Devices::FunctionDiscovery::PKEY_Device_FriendlyName;
use windows::Win32::Media::Audio::{
    DEVICE_STATE_ACTIVE, IAudioClient, IMMDevice, IMMDeviceEnumerator, MMDeviceEnumerator,
    eCapture, eConsole, eRender,
};
use windows::Win32::System::Com::StructuredStorage::PropVariantToStringAlloc;
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance, CoTaskMemFree, STGM_READ};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Direction {
    Output,
    Input,
}

#[derive(Clone, Debug)]
pub struct Endpoint {
    /// The Windows endpoint ID, stable across restarts while the device stays installed.
    pub id: String,
    pub name: String,
    pub direction: Direction,
    /// True for the device Windows uses by default in this direction.
    pub is_default: bool,
    pub sample_rate: u32,
    pub channels: u16,
}

pub fn endpoints() -> Result<Vec<Endpoint>, CapabilityError> {
    crate::com::initialise()?;
    // SAFETY: creating a system COM class with no aggregation.
    let enumerator: IMMDeviceEnumerator =
        unsafe { CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)? };
    let mut found = Vec::new();
    for (flow, direction) in [(eRender, Direction::Output), (eCapture, Direction::Input)] {
        // A machine with no device in this direction has no default; that is not an error.
        // SAFETY: the returned device is only read, through the safe wrapper.
        let default_id = unsafe { enumerator.GetDefaultAudioEndpoint(flow, eConsole) }
            .ok()
            .and_then(|device| device_id(&device).ok());
        // SAFETY: the collection and its indexes are used only within the reported count.
        unsafe {
            let devices = enumerator.EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE)?;
            for index in 0..devices.GetCount()? {
                let device = devices.Item(index)?;
                let id = device_id(&device)?;
                let is_default = default_id.as_deref() == Some(id.as_str());
                found.push(describe(&device, id, direction, is_default)?);
            }
        }
    }
    Ok(found)
}

fn device_id(device: &IMMDevice) -> Result<String, CapabilityError> {
    // SAFETY: the ID string Windows returns is read once and then freed.
    unsafe {
        let id = device.GetId()?;
        let text = id.to_string().unwrap_or_default();
        CoTaskMemFree(Some(id.0.cast()));
        Ok(text)
    }
}

fn describe(
    device: &IMMDevice,
    id: String,
    direction: Direction,
    is_default: bool,
) -> Result<Endpoint, CapabilityError> {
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
            id,
            name,
            direction,
            is_default,
            sample_rate,
            channels,
        })
    }
}
