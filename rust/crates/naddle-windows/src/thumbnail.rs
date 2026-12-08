//! Makes the still image Studio shows for a clip, at the moment `naddle_core::thumbnail_at` picks.

use crate::CapabilityError;
use crate::capability::frame_size;
use crate::media_foundation::MediaFoundation;
use naddle_core::{ClipInfo, read_info, thumbnail_at, thumbnail_path, write_info};
use std::path::{Path, PathBuf};
use std::time::Duration;
use windows::Win32::Foundation::GENERIC_WRITE;
use windows::Win32::Graphics::Imaging::*;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows::Win32::System::Com::{CLSCTX_INPROC_SERVER, CoCreateInstance};
use windows::core::{GUID, HSTRING};

pub const THUMBNAIL_WIDTH: u32 = 480;

/// Reads the clip's frame and writes its JPEG thumbnail. The JPEG is written under a temporary
/// name and renamed, so Studio never sees half of one. The clip's length is kept in its info
/// file the first time it is read, so the Library can show it.
pub fn write_thumbnail(clip: &Path) -> Result<PathBuf, CapabilityError> {
    let target =
        thumbnail_path(clip).ok_or_else(|| CapabilityError("the clip has no name".into()))?;
    let folder = target
        .parent()
        .ok_or_else(|| CapabilityError("the thumbnail has no folder".into()))?;
    std::fs::create_dir_all(folder).map_err(|error| CapabilityError(error.to_string()))?;
    let temporary = target.with_extension("jpg.partial");
    let _started = MediaFoundation::start()?;
    let mut info = read_info(clip);
    let (pixels, width, height, length) = frame_for_thumbnail(clip, &info)?;
    if let Err(error) = write_jpeg(&pixels, width, height, &temporary) {
        let _ = std::fs::remove_file(&temporary);
        return Err(error);
    }
    std::fs::rename(&temporary, &target).map_err(|error| {
        let _ = std::fs::remove_file(&temporary);
        CapabilityError(error.to_string())
    })?;
    // The thumbnail from before they had a version is not needed any more.
    if let Some(name) = clip.file_name() {
        let _ = std::fs::remove_file(folder.join(format!("{}.jpg", name.to_string_lossy())));
    }
    if info.length.is_none() && !length.is_zero() {
        info.length = Some(length);
        // A convenience, like the thumbnail itself.
        let _ = write_info(clip, &info);
    }
    Ok(target)
}

/// Decodes the frame at `thumbnail_at` to 32-bit RGB, top row first, and returns the pixels with
/// their size and the clip's length.
fn frame_for_thumbnail(
    clip: &Path,
    info: &ClipInfo,
) -> Result<(Vec<u8>, u32, u32, Duration), CapabilityError> {
    // SAFETY: the reader lives on this thread; every output pointer is a valid local.
    unsafe {
        let mut attributes = None;
        MFCreateAttributes(&mut attributes, 1)?;
        let attributes =
            attributes.ok_or_else(|| CapabilityError("no reader attributes".into()))?;
        // Lets the reader decode the video, so the output is plain pixels.
        attributes.SetUINT32(&MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, 1)?;
        let reader = MFCreateSourceReaderFromURL(&HSTRING::from(clip), &attributes)?;

        let mut video = None;
        let mut index = 0u32;
        while let Ok(kind) = reader.GetNativeMediaType(index, 0) {
            let is_video = kind
                .GetGUID(&MF_MT_MAJOR_TYPE)
                .is_ok_and(|major| major == MFMediaType_Video);
            reader.SetStreamSelection(index, is_video)?;
            if is_video && video.is_none() {
                video = Some(index);
            }
            index += 1;
        }
        let video = video.ok_or_else(|| CapabilityError("the clip has no video".into()))?;

        let rgb = MFCreateMediaType()?;
        rgb.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
        rgb.SetGUID(&MF_MT_SUBTYPE, &MFVideoFormat_RGB32)?;
        reader.SetCurrentMediaType(video, None, &rgb)?;
        let current = reader.GetCurrentMediaType(video)?;
        // The frame size is packed as width in the high 32 bits and height in the low 32 bits.
        let size = current.GetUINT64(&MF_MT_FRAME_SIZE)?;
        let (coded_width, coded_height) = frame_size(size)?;
        // Decoders pad to blocks of 16; the aperture is the part that holds the picture.
        let mut aperture = MFVideoArea::default();
        let bytes = std::slice::from_raw_parts_mut(
            (&raw mut aperture).cast::<u8>(),
            size_of::<MFVideoArea>(),
        );
        let (width, height) = match current.GetBlob(&MF_MT_MINIMUM_DISPLAY_APERTURE, bytes, None) {
            Ok(()) if aperture.Area.cx > 0 && aperture.Area.cy > 0 => (
                coded_width.min(aperture.Area.cx as u32),
                coded_height.min(aperture.Area.cy as u32),
            ),
            _ => (coded_width, coded_height),
        };
        // A negative stride means the bottom row comes first in memory.
        let stride = current
            .GetUINT32(&MF_MT_DEFAULT_STRIDE)
            .map(|value| value as i32)
            .unwrap_or(coded_width as i32 * 4);

        let duration = reader
            .GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE.0 as u32, &MF_PD_DURATION)
            .ok()
            .and_then(|value| u64::try_from(&value).ok())
            .unwrap_or(0);
        // The duration is in units of 100 ns.
        let length = Duration::from_nanos(duration.saturating_mul(100));
        let target = (thumbnail_at(length, info).as_nanos() / 100) as u64;
        if target > 0 {
            let position = PROPVARIANT::from(target as i64);
            // Seeking lands on an earlier key frame; the loop below reads up to the target.
            reader.SetCurrentPosition(&GUID::zeroed(), &position)?;
        }

        let mut chosen = None;
        for _ in 0..2_000 {
            let mut flags = 0;
            let mut time = 0;
            let mut sample = None;
            reader.ReadSample(
                video,
                0,
                None,
                Some(&mut flags),
                Some(&mut time),
                Some(&mut sample),
            )?;
            if flags & MF_SOURCE_READERF_ERROR.0 as u32 != 0 {
                return Err(CapabilityError("the clip could not be read".into()));
            }
            if let Some(sample) = sample {
                chosen = Some(sample);
                if time as u64 >= target {
                    break;
                }
            }
            if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                break;
            }
        }
        let sample = chosen.ok_or_else(|| CapabilityError("no frame could be read".into()))?;
        let buffer = sample.ConvertToContiguousBuffer()?;
        let mut data = std::ptr::null_mut();
        let mut locked = 0;
        buffer.Lock(&mut data, None, Some(&mut locked))?;
        // SAFETY: Lock returned `locked` readable bytes that stay valid until Unlock below.
        let bytes = std::slice::from_raw_parts(data, locked as usize);
        let row = stride.unsigned_abs() as usize;
        let (w, h) = (width as usize, height as usize);
        let mut pixels = Vec::with_capacity(w * h * 4);
        for y in 0..h {
            let source = if stride < 0 {
                coded_height as usize - 1 - y
            } else {
                y
            };
            let start = source * row;
            pixels.extend_from_slice(&bytes[start..start + w * 4]);
        }
        buffer.Unlock()?;
        Ok((pixels, width, height, length))
    }
}

/// Scales the frame to `THUMBNAIL_WIDTH` and writes it as a JPEG.
fn write_jpeg(pixels: &[u8], width: u32, height: u32, path: &Path) -> Result<(), CapabilityError> {
    let new_size = (
        THUMBNAIL_WIDTH.min(width).max(1),
        ((height as u64 * THUMBNAIL_WIDTH.min(width) as u64) / width.max(1) as u64).max(1) as u32,
    );
    write_picture(
        pixels,
        (width, height),
        new_size,
        &GUID_ContainerFormatJpeg,
        path,
    )
}

/// Writes 32-bit pixels, top row first, as a picture of the given size and format.
pub(crate) fn write_picture(
    pixels: &[u8],
    (width, height): (u32, u32),
    (new_width, new_height): (u32, u32),
    format: &GUID,
    path: &Path,
) -> Result<(), CapabilityError> {
    crate::com::initialise()?;
    // SAFETY: COM objects are created and used on this thread; the stream is dropped (closing the
    // file) before the caller renames it.
    unsafe {
        let factory: IWICImagingFactory =
            CoCreateInstance(&CLSID_WICImagingFactory, None, CLSCTX_INPROC_SERVER)?;
        let bitmap = factory.CreateBitmapFromMemory(
            width,
            height,
            &GUID_WICPixelFormat32bppBGR,
            width * 4,
            pixels,
        )?;
        let scaler = factory.CreateBitmapScaler()?;
        scaler.Initialize(
            &bitmap,
            new_width,
            new_height,
            WICBitmapInterpolationModeFant,
        )?;
        let converter = factory.CreateFormatConverter()?;
        converter.Initialize(
            &scaler,
            &GUID_WICPixelFormat24bppBGR,
            WICBitmapDitherTypeNone,
            None,
            0.0,
            WICBitmapPaletteTypeCustom,
        )?;
        let stream = factory.CreateStream()?;
        stream.InitializeFromFilename(&HSTRING::from(path), GENERIC_WRITE.0)?;
        let encoder = factory.CreateEncoder(format, std::ptr::null())?;
        encoder.Initialize(&stream, WICBitmapEncoderNoCache)?;
        let mut frame = None;
        let mut options = None;
        encoder.CreateNewFrame(&mut frame, &mut options)?;
        let frame = frame.ok_or_else(|| CapabilityError("the picture was not created".into()))?;
        frame.Initialize(options.as_ref())?;
        frame.SetSize(new_width, new_height)?;
        let mut pixel_format = GUID_WICPixelFormat24bppBGR;
        frame.SetPixelFormat(&mut pixel_format)?;
        frame.WriteSource(&converter, std::ptr::null())?;
        frame.Commit()?;
        encoder.Commit()?;
        drop(stream);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{frame_for_thumbnail, write_thumbnail};
    use crate::media_foundation::MediaFoundation;
    use crate::test_clip::{SIZE, write_synthetic_clip};
    use naddle_core::{ClipInfo, read_info, thumbnail_path};

    #[test]
    fn a_clip_gets_a_jpeg_thumbnail_and_its_length_in_the_dot_folders() {
        let folder = std::env::temp_dir().join(format!("naddle-v3-thumb-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&folder);
        std::fs::create_dir_all(&folder).unwrap();
        let clip = folder.join("clip.mp4");
        let _media = MediaFoundation::start().unwrap();
        if write_synthetic_clip(&clip) {
            let (pixels, width, height, length) =
                frame_for_thumbnail(&clip, &ClipInfo::default()).unwrap();
            assert_eq!((width, height), SIZE, "padding is cut off");
            assert!((2.5..3.5).contains(&length.as_secs_f64()), "{length:?}");
            let blue = |row: u32| pixels[((row * width + width / 2) * 4) as usize];
            assert!(blue(0) > 200 && blue(height - 1) < 50, "the right way up");
            // A thumbnail from before they had a version.
            let old = folder.join(".thumbs").join("clip.mp4.jpg");
            std::fs::create_dir_all(old.parent().unwrap()).unwrap();
            std::fs::write(&old, b"old").unwrap();
            let thumb = write_thumbnail(&clip).unwrap();
            assert_eq!(thumb, thumbnail_path(&clip).unwrap());
            let bytes = std::fs::read(&thumb).unwrap();
            assert_eq!(&bytes[..3], &[0xFF, 0xD8, 0xFF]);
            assert!(!thumb.with_extension("jpg.partial").exists());
            assert!(!old.exists(), "the old thumbnail is gone");
            assert_eq!(read_info(&clip).length, Some(length));
        }
        let _ = std::fs::remove_dir_all(&folder);
    }
}
