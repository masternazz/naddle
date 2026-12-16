//! Lists audio endpoints and their shared-mode format, and the programs that have sound open on
//! them. No audio stream is opened.

use crate::CapabilityError;
use std::path::PathBuf;
use windows::Win32::Devices::FunctionDiscovery::PKEY_Device_FriendlyName;
use windows::Win32::Foundation::S_OK;
use windows::Win32::Media::Audio::{
    AudioSessionStateExpired, DEVICE_STATE_ACTIVE, IAudioClient, IAudioSessionControl2,
    IAudioSessionManager2, IMMDevice, IMMDeviceEnumerator, MMDeviceEnumerator, eCapture, eConsole,
    eRender,
};
use windows::Win32::System::Com::StructuredStorage::PropVariantToStringAlloc;
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance, CoTaskMemFree, STGM_READ};
use windows::core::Interface;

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

/// Naddle's own programs, which are never offered.
const NADDLE: [&str; 2] = ["naddle-host.exe", "naddle-studio.exe"];

/// The programs with sound open on an output device, as the Windows volume mixer lists them: file
/// names such as `Spotify.exe`, sorted, without Naddle and the system sounds. Windows is only asked
/// for its list; no stream is opened. Empty if Windows cannot be asked.
pub fn playing_programs() -> Vec<String> {
    program_names(session_programs().unwrap_or_default())
}

/// The program file of every audio session on every active output device.
fn session_programs() -> Result<Vec<PathBuf>, CapabilityError> {
    crate::com::initialise()?;
    // SAFETY: creating a system COM class with no aggregation.
    let enumerator: IMMDeviceEnumerator =
        unsafe { CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)? };
    let mut found = Vec::new();
    // SAFETY: the collections and their indexes are used only within the reported counts, and
    // every object is only read through the safe wrappers. No audio stream is opened.
    unsafe {
        let devices = enumerator.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE)?;
        for index in 0..devices.GetCount()? {
            // A device unplugged meanwhile is skipped.
            let Ok(device) = devices.Item(index) else {
                continue;
            };
            let Ok(manager) = device.Activate::<IAudioSessionManager2>(CLSCTX_ALL, None) else {
                continue;
            };
            let Ok(sessions) = manager.GetSessionEnumerator() else {
                continue;
            };
            for at in 0..sessions.GetCount().unwrap_or(0) {
                let Ok(session) = sessions.GetSession(at) else {
                    continue;
                };
                let Ok(session) = session.cast::<IAudioSessionControl2>() else {
                    continue;
                };
                if matches!(session.GetState(), Ok(state) if state == AudioSessionStateExpired) {
                    continue;
                }
                // The system sounds: S_OK means it is, and some builds give it a real process id.
                if session.IsSystemSoundsSession() == S_OK {
                    continue;
                }
                // Process 0 is the system sounds too.
                match session.GetProcessId() {
                    Ok(process) if process != 0 => {
                        found.extend(crate::foreground::executable(process));
                    }
                    _ => {}
                }
            }
        }
    }
    Ok(found)
}

/// File names, each once, sorted as people read them, without Naddle's own.
pub(crate) fn program_names(images: Vec<PathBuf>) -> Vec<String> {
    let mut names: Vec<String> = images
        .iter()
        .filter_map(|image| image.file_name()?.to_str().map(String::from))
        .filter(|name| !NADDLE.iter().any(|own| own.eq_ignore_ascii_case(name)))
        .collect();
    names.sort_by_key(|name| name.to_lowercase());
    names.dedup_by(|a, b| a.eq_ignore_ascii_case(b));
    names
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn playing_programs_are_named_once_sorted_and_without_naddle() {
        let images = [
            r"C:\Users\a\AppData\Roaming\Spotify\Spotify.exe",
            r"C:\Users\a\AppData\Local\Programs\Naddle V3\naddle-host.exe",
            r"C:\Users\a\AppData\Local\Discord\app-1.0\Discord.exe",
            r"C:\Users\a\AppData\Local\Discord\app-1.0\discord.exe",
            r"C:\Program Files\Naddle V3\Naddle-Studio.exe",
            r"C:\Games\aim.exe",
        ];
        let names = program_names(images.into_iter().map(PathBuf::from).collect());
        assert_eq!(names, ["aim.exe", "Discord.exe", "Spotify.exe"]);
        assert!(program_names(Vec::new()).is_empty());
    }
}
