//! BGRA to NV12 on the processor, for machines without a video processor on the GPU.

/// BT.709 studio range, matching the GPU path. `bgra` has `stride` bytes per row; `width` and
/// `height` are even and no larger than the source.
pub(crate) fn from_bgra(bgra: &[u8], stride: usize, width: usize, height: usize) -> Vec<u8> {
    let mut nv12 = vec![0; width * height * 3 / 2];
    let (luma, chroma) = nv12.split_at_mut(width * height);
    for (row, output) in luma.chunks_exact_mut(width).enumerate() {
        let input = &bgra[row * stride..][..width * 4];
        for (y, pixel) in output.iter_mut().zip(input.chunks_exact(4)) {
            let [b, g, r] = [0, 1, 2].map(|i| i32::from(pixel[i]));
            *y = (16 + ((47 * r + 157 * g + 16 * b + 128) >> 8)) as u8;
        }
    }
    for (row, output) in chroma.chunks_exact_mut(width).enumerate() {
        let top = &bgra[row * 2 * stride..][..width * 4];
        let bottom = &bgra[(row * 2 + 1) * stride..][..width * 4];
        for (column, uv) in output.chunks_exact_mut(2).enumerate() {
            // One colour sample covers a 2x2 block, so the block is averaged.
            let [b, g, r] = [0, 1, 2].map(|i| {
                let at = column * 8 + i;
                [top[at], top[at + 4], bottom[at], bottom[at + 4]]
                    .iter()
                    .map(|&v| i32::from(v))
                    .sum::<i32>()
                    / 4
            });
            uv[0] = (128 + ((-26 * r - 87 * g + 112 * b + 128) >> 8)) as u8;
            uv[1] = (128 + ((112 * r - 102 * g - 10 * b + 128) >> 8)) as u8;
        }
    }
    nv12
}

#[cfg(test)]
mod tests {
    use super::from_bgra;

    fn solid(b: u8, g: u8, r: u8) -> [u8; 3] {
        // 2x2 picture inside rows padded to 12 bytes.
        let row = [b, g, r, 255, b, g, r, 255, 9, 9, 9, 9];
        let nv12 = from_bgra(&[row, row].concat(), 12, 2, 2);
        assert!(nv12[..4].iter().all(|&y| y == nv12[0]));
        [nv12[0], nv12[4], nv12[5]]
    }

    #[test]
    fn reference_colours_match_bt709_studio_range() {
        let close = |actual: [u8; 3], expected: [u8; 3]| {
            actual.iter().zip(expected).all(|(a, e)| a.abs_diff(e) <= 1)
        };
        for (bgr, yuv) in [
            ([0, 0, 0], [16, 128, 128]),
            ([255, 255, 255], [235, 128, 128]),
            ([0, 0, 255], [63, 102, 240]),
            ([0, 255, 0], [173, 42, 26]),
            ([255, 0, 0], [32, 240, 118]),
        ] {
            let actual = solid(bgr[0], bgr[1], bgr[2]);
            assert!(close(actual, yuv), "{bgr:?} gave {actual:?}");
        }
    }
}
