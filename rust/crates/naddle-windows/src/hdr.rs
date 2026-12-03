//! Whether a monitor is showing HDR right now, and how bright Windows draws SDR white on it.

use windows::Win32::Devices::Display::{
    DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
    DISPLAYCONFIG_DEVICE_INFO_HEADER, DISPLAYCONFIG_MODE_INFO, DISPLAYCONFIG_PATH_INFO,
    DISPLAYCONFIG_SDR_WHITE_LEVEL, DISPLAYCONFIG_SOURCE_DEVICE_NAME, DisplayConfigGetDeviceInfo,
    GetDisplayConfigBufferSizes, QDC_ONLY_ACTIVE_PATHS, QueryDisplayConfig,
};
use windows::Win32::Graphics::Dxgi::Common::DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIFactory1, IDXGIOutput6};
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::core::Interface;

/// Windows' own SDR white when the level cannot be read: 80 nits is 1.0 in scRGB.
const DEFAULT_WHITE: f32 = 80.0;

/// The SDR white level in nits if `monitor` is in HDR now, `None` for an SDR monitor (or one
/// that cannot be found). A fresh factory each call, since a cached one does not see changes.
pub(crate) fn sdr_white_nits(monitor: HMONITOR) -> Option<f32> {
    // SAFETY: a factory and the adapters and outputs under it are only read; enumeration ends
    // with an error.
    unsafe {
        let factory: IDXGIFactory1 = CreateDXGIFactory1().ok()?;
        for adapter in (0..).map_while(|index| factory.EnumAdapters1(index).ok()) {
            for output in (0..).map_while(|index| adapter.EnumOutputs(index).ok()) {
                let Ok(description) = output.cast::<IDXGIOutput6>().and_then(|o| o.GetDesc1())
                else {
                    continue;
                };
                if description.Monitor != monitor {
                    continue;
                }
                if description.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 {
                    return None;
                }
                return Some(white_level(&description.DeviceName).unwrap_or(DEFAULT_WHITE));
            }
        }
    }
    None
}

fn header(
    kind: windows::Win32::Devices::Display::DISPLAYCONFIG_DEVICE_INFO_TYPE,
    size: usize,
    path: &windows::Win32::Foundation::LUID,
    id: u32,
) -> DISPLAYCONFIG_DEVICE_INFO_HEADER {
    DISPLAYCONFIG_DEVICE_INFO_HEADER {
        r#type: kind,
        size: size as u32,
        adapterId: *path,
        id,
    }
}

/// SDR white in nits for the display whose GDI name (such as `\\.\DISPLAY1`) is `name`.
fn white_level(name: &[u16]) -> Option<f32> {
    let end = name.iter().position(|&c| c == 0).unwrap_or(name.len());
    // SAFETY: the arrays are sized by the calls that fill them; each request structure is a
    // local that outlives its call and starts with the header Windows expects.
    unsafe {
        let (mut paths, mut modes) = (0, 0);
        GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &mut paths, &mut modes)
            .ok()
            .ok()?;
        let mut path_list = vec![DISPLAYCONFIG_PATH_INFO::default(); paths as usize];
        let mut mode_list = vec![DISPLAYCONFIG_MODE_INFO::default(); modes as usize];
        QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS,
            &mut paths,
            path_list.as_mut_ptr(),
            &mut modes,
            mode_list.as_mut_ptr(),
            None,
        )
        .ok()
        .ok()?;
        for path in &path_list[..paths as usize] {
            let mut source = DISPLAYCONFIG_SOURCE_DEVICE_NAME {
                header: header(
                    DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                    size_of::<DISPLAYCONFIG_SOURCE_DEVICE_NAME>(),
                    &path.sourceInfo.adapterId,
                    path.sourceInfo.id,
                ),
                ..Default::default()
            };
            if DisplayConfigGetDeviceInfo(&mut source.header) != 0 {
                continue;
            }
            let found = &source.viewGdiDeviceName;
            let found_end = found.iter().position(|&c| c == 0).unwrap_or(found.len());
            if found[..found_end] != name[..end] {
                continue;
            }
            let mut white = DISPLAYCONFIG_SDR_WHITE_LEVEL {
                header: header(
                    DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL,
                    size_of::<DISPLAYCONFIG_SDR_WHITE_LEVEL>(),
                    &path.targetInfo.adapterId,
                    path.targetInfo.id,
                ),
                ..Default::default()
            };
            if DisplayConfigGetDeviceInfo(&mut white.header) != 0 || white.SDRWhiteLevel == 0 {
                return None;
            }
            // 1000 means 80 nits.
            return Some(white.SDRWhiteLevel as f32 * 80.0 / 1000.0);
        }
    }
    None
}
