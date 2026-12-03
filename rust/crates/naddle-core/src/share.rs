//! Sizes for the sharing export: where the crop lands, how big the picture is and how many bits
//! it may use. No files, no Windows.

use crate::edit::Shape;

/// AAC at 192 kbit/s, which is what every sound track in a clip is.
const AUDIO_BYTES_PER_SECOND: f64 = 24_000.0;
/// Container headers and the sound's packet tables.
const CONTAINER_BYTES: f64 = 30_000.0;
/// Encoders overshoot their target a little; this much of the limit is planned for.
const PLANNED: f64 = 0.92;
/// Bits per pixel per frame: enough for a clean picture, and the least that still looks like one.
const GOOD: f64 = 0.07;
const MOST: f64 = 0.15;
const LEAST: f64 = 0.05;
const MIN_HEIGHT: u32 = 144;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ShareQuality {
    pub bits_per_second: u32,
    /// The height of the picture to encode: the one asked for, or smaller when the limit leaves
    /// too few bits for it.
    pub height: u32,
}

/// The picture is `width` by `height` at `fps`; the clip lasts `seconds` and the file may be
/// `max_megabytes` (1 MB is 1,000,000 bytes). The bits are for the picture alone.
pub fn share_quality(
    seconds: f64,
    width: u32,
    height: u32,
    fps: u32,
    max_megabytes: Option<u32>,
) -> ShareQuality {
    let (w, h, fps) = (f64::from(width), f64::from(height), f64::from(fps.max(1)));
    let Some(limit) = max_megabytes else {
        let bits = (w * h * fps * GOOD).clamp(400_000.0, 20_000_000.0);
        return ShareQuality {
            bits_per_second: bits as u32,
            height,
        };
    };
    let bytes = f64::from(limit) * 1_000_000.0 * PLANNED
        - seconds * AUDIO_BYTES_PER_SECOND
        - CONTAINER_BYTES;
    let available = (bytes * 8.0 / seconds.max(0.1)).max(100_000.0);
    let needed = w * h * fps * LEAST;
    // Pixels grow with the square of the height, so the height follows the square root.
    let height = if available < needed {
        let lower = (h * (available / needed).sqrt()) as u32 & !1;
        lower.clamp(MIN_HEIGHT.min(height), height)
    } else {
        height
    };
    let shrunk = f64::from(height) / h;
    let cap = w * shrunk * f64::from(height) * fps * MOST;
    ShareQuality {
        bits_per_second: available.min(cap).max(100_000.0) as u32,
        height,
    }
}

fn even(n: u32) -> u32 {
    n & !1
}

/// The part of a `source` sized picture the shape shows: left, top, width, height, all even.
/// A vertical or square window is as tall as the picture; `center_percent` is where its middle
/// is across the picture, kept inside it. A source narrower than the shape keeps its whole
/// width and is cut at the top and bottom instead.
pub fn share_crop(source: (u32, u32), shape: Shape) -> (u32, u32, u32, u32) {
    let (w, h) = (even(source.0.max(2)), even(source.1.max(2)));
    let (aw, ah, center) = match shape {
        Shape::Original => return (0, 0, w, h),
        Shape::Vertical { center_percent } => (9u64, 16u64, center_percent),
        Shape::Square { center_percent } => (1, 1, center_percent),
    };
    let wide_enough = u64::from(w) * ah >= u64::from(h) * aw;
    let round = |n: u64, d: u64| ((n * 2 + d) / (2 * d)) as u32;
    let (cw, ch) = if wide_enough {
        ((round(u64::from(h) * aw, ah) + 1) & !1, h)
    } else {
        (w, even(round(u64::from(w) * ah, aw)))
    };
    let (cw, ch) = (cw.min(w), ch.min(h));
    let middle = u64::from(w) * u64::from(center.min(100)) / 100;
    let left = (middle.saturating_sub(u64::from(cw) / 2) as u32).min(w - cw);
    (even(left), even((h - ch) / 2), cw, ch)
}

/// The size of the finished picture: the crop scaled down to `height`, never up, with even sides.
pub fn share_size(crop: (u32, u32, u32, u32), height: u32) -> (u32, u32) {
    let (cw, ch) = (crop.2.max(2), crop.3.max(2));
    let height = even(height.clamp(2, ch)).max(2);
    if height == ch {
        return (cw, ch);
    }
    let width = (u64::from(cw) * u64::from(height) * 2 + u64::from(ch)) / (2 * u64::from(ch));
    (even(width as u32).max(2), height)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_limit_gives_a_bitrate_that_follows_size_and_rate() {
        let at = |w, h, fps| share_quality(60.0, w, h, fps, None);
        let (big, small) = (at(1920, 1080, 60), at(1280, 720, 30));
        assert!(big.bits_per_second > 3 * small.bits_per_second);
        assert_eq!((big.height, small.height), (1080, 720));
        assert!(small.bits_per_second > 1_500_000 && small.bits_per_second < 3_000_000);
    }

    #[test]
    fn a_limit_lowers_the_bits_and_then_the_height_and_always_fits() {
        // Plenty of room: nothing lowered.
        let roomy = share_quality(10.0, 1920, 1080, 30, Some(100));
        assert_eq!(roomy.height, 1080);
        // A minute of 1080p60 into 20 MB cannot keep 1080 lines.
        let tight = share_quality(60.0, 1920, 1080, 60, Some(20));
        assert!(
            tight.height < 1080 && tight.height.is_multiple_of(2),
            "{tight:?}"
        );
        for (seconds, limit) in [(60.0, 20), (200.0, 40), (5.0, 8), (120.0, 50)] {
            let q = share_quality(seconds, 1920, 1080, 60, Some(limit));
            let bytes = q.bits_per_second as f64 * seconds / 8.0 + seconds * 24_000.0;
            assert!(
                bytes < f64::from(limit) * 1e6,
                "{seconds} s {limit} MB: {q:?}"
            );
        }
        // Never below the least height, never panics on nonsense.
        let hopeless = share_quality(7200.0, 1920, 1080, 60, Some(1));
        assert!(hopeless.height >= MIN_HEIGHT);
        let _ = share_quality(0.0, 2, 2, 0, Some(1));
    }

    #[test]
    fn the_crop_lands_where_asked_and_stays_inside() {
        let v = |c| share_crop((1920, 1080), Shape::Vertical { center_percent: c });
        assert_eq!(v(50), (656, 0, 608, 1080));
        assert_eq!(v(0), (0, 0, 608, 1080));
        assert_eq!(v(100), (1312, 0, 608, 1080));
        assert_eq!(v(255), (1312, 0, 608, 1080));
        let s = |c| share_crop((1920, 1080), Shape::Square { center_percent: c });
        assert_eq!(s(50), (420, 0, 1080, 1080));
        assert_eq!(s(10), (0, 0, 1080, 1080));
        assert_eq!(s(100), (840, 0, 1080, 1080));
        assert_eq!(
            share_crop((1920, 1080), Shape::Original),
            (0, 0, 1920, 1080)
        );
        // A tall source is cut at top and bottom.
        assert_eq!(
            share_crop((1080, 2400), Shape::Vertical { center_percent: 50 }),
            (0, 240, 1080, 1920)
        );
    }

    #[test]
    fn the_picture_is_never_scaled_up_and_sides_are_even() {
        let crop = share_crop((1920, 1080), Shape::Vertical { center_percent: 50 });
        assert_eq!(share_size(crop, 1080), (608, 1080));
        assert_eq!(share_size(crop, 2000), (608, 1080));
        assert_eq!(share_size(crop, 720), (404, 720));
        let full = share_crop((3840, 2160), Shape::Original);
        assert_eq!(share_size(full, 1080), (1920, 1080));
        assert_eq!(share_size(full, 480), (852, 480));
        let square = share_crop((1920, 1080), Shape::Square { center_percent: 50 });
        assert_eq!(share_size(square, 480), (480, 480));
    }
}
