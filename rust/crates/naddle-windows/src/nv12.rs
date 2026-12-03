//! BGRA to NV12 on the processor, for machines without a video processor on the GPU.

/// BT.709 studio range, matching the GPU path. `bgra` has `stride` bytes per row and holds a
/// `source` sized picture; the result is `out` sized (even dimensions), each output pixel taking
/// the source pixel at its centre.
// ponytail: point sampling aliases fine detail on big reductions; average a block per pixel if
// the fallback path is ever judged on looks.
pub(crate) fn from_bgra(
    bgra: &[u8],
    stride: usize,
    source: (usize, usize),
    out: (usize, usize),
) -> Vec<u8> {
    let (width, height) = out;
    let column = |x: usize| ((2 * x + 1) * source.0 / (2 * width)) * 4;
    let row = |y: usize| &bgra[((2 * y + 1) * source.1 / (2 * height)) * stride..];
    let columns: Vec<usize> = (0..width).map(column).collect();
    let mut nv12 = vec![0; width * height * 3 / 2];
    let (luma, chroma) = nv12.split_at_mut(width * height);
    for (y, output) in luma.chunks_exact_mut(width).enumerate() {
        let input = row(y);
        for (y, &at) in output.iter_mut().zip(&columns) {
            let [b, g, r] = [0, 1, 2].map(|i| i32::from(input[at + i]));
            *y = (16 + ((47 * r + 157 * g + 16 * b + 128) >> 8)) as u8;
        }
    }
    for (y, output) in chroma.chunks_exact_mut(width).enumerate() {
        let (top, bottom) = (row(y * 2), row(y * 2 + 1));
        for (x, uv) in output.chunks_exact_mut(2).enumerate() {
            // One colour sample covers a 2x2 block, so the block is averaged.
            let [b, g, r] = [0, 1, 2].map(|i| {
                let (left, right) = (columns[x * 2] + i, columns[x * 2 + 1] + i);
                [top[left], top[right], bottom[left], bottom[right]]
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
        let nv12 = from_bgra(&[row, row].concat(), 12, (2, 2), (2, 2));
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

    #[test]
    fn scaling_keeps_colour_and_picks_the_nearest_pixels() {
        // 4x4: left half red, right half blue, shrunk to 2x2 keeps one of each per row.
        let pixel = |x: usize| {
            if x < 2 {
                [0, 0, 255, 255]
            } else {
                [255, 0, 0, 255]
            }
        };
        let row: Vec<u8> = (0..4).flat_map(pixel).collect();
        let nv12 = from_bgra(&row.repeat(4), 16, (4, 4), (2, 2));
        assert!(nv12[0].abs_diff(63) <= 1 && nv12[1].abs_diff(32) <= 1);
        assert_eq!(nv12.len(), 6);
    }
}
