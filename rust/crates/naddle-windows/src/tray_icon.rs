//! Draws the tray icon at the exact size the taskbar wants. Each state has its own shape, so the
//! icons can be told apart without seeing colour.

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum TrayIcon {
    /// Nothing is being captured: the open ring of the Naddle icon.
    #[default]
    Idle,
    /// The replay is being kept: the whole Naddle icon.
    Ready,
    /// A session is being recorded: a disc.
    Recording,
    /// Two bars.
    Paused,
    /// A warning triangle.
    Attention,
}

/// Points tested across and down one pixel, for smooth edges.
const SAMPLES: usize = 8;

impl TrayIcon {
    /// Red, green and blue. Mid tones, at least 3 to 1 against the dark and the
    /// light taskbar.
    fn colour(self) -> [u8; 3] {
        match self {
            Self::Idle | Self::Paused => [0x7c, 0x82, 0x90],
            Self::Ready => [0x1a, 0x9a, 0x5c],
            Self::Recording => [0xe5, 0x3e, 0x3e],
            Self::Attention => [0xc4, 0x75, 0x05],
        }
    }

    /// Whether the shape covers a point. `x` and `y` are in pixels from the centre; straight
    /// edges lie on whole pixels, which keeps them sharp.
    fn covers(self, size: f32, x: f32, y: f32) -> bool {
        let half = size / 2.0;
        let pixels = |sixteenths: f32| (sixteenths * size / 16.0).round().max(1.0);
        let distance = x.hypot(y);
        match self {
            Self::Idle | Self::Ready => {
                let ring = (half - size * 0.16..=half).contains(&distance);
                // The gap leans to the right, as in the Naddle icon.
                let angle = x.atan2(-y).to_degrees();
                let gap = (-20.0..30.0).contains(&angle);
                (ring && !gap) || (self == Self::Ready && distance <= pixels(3.0))
            }
            Self::Recording => distance <= half - pixels(1.0),
            Self::Paused => {
                let (inner, width) = (pixels(1.25), pixels(4.5));
                (inner..=inner + width).contains(&x.abs()) && y.abs() <= half - pixels(2.0)
            }
            Self::Attention => {
                let (top, bottom) = (-half, half - pixels(1.0));
                let inside = (top..=bottom).contains(&y)
                    && x.abs() <= half * (y - top + 1.0) / (bottom - top + 1.0);
                let mark = x.abs() <= pixels(0.9)
                    && ((top + pixels(5.0)..=bottom - pixels(5.0)).contains(&y)
                        || (bottom - pixels(4.0)..=bottom - pixels(2.0)).contains(&y));
                inside && !mark
            }
        }
    }

    /// `size` rows of `size` pixels from the top, each blue, green, red and opacity.
    pub(crate) fn pixels(self, size: usize) -> Vec<u8> {
        let [red, green, blue] = self.colour();
        let point = |pixel: usize, sample: usize| {
            pixel as f32 + (sample as f32 + 0.5) / SAMPLES as f32 - size as f32 / 2.0
        };
        let mut pixels = Vec::with_capacity(size * size * 4);
        for row in 0..size {
            for column in 0..size {
                let covered = (0..SAMPLES * SAMPLES)
                    .filter(|i| {
                        let (x, y) = (point(column, i % SAMPLES), point(row, i / SAMPLES));
                        self.covers(size as f32, x, y)
                    })
                    .count();
                let opacity = covered * 255 / (SAMPLES * SAMPLES);
                pixels.extend([blue, green, red, opacity as u8]);
            }
        }
        pixels
    }
}

#[cfg(test)]
mod tests {
    use super::TrayIcon::*;

    #[test]
    fn every_state_has_its_own_shape_at_every_size() {
        for size in [16, 20, 24, 32, 40] {
            let shapes = [Idle, Ready, Recording, Paused, Attention].map(|icon| {
                let pixels = icon.pixels(size);
                assert_eq!(pixels.len(), size * size * 4);
                pixels.into_iter().skip(3).step_by(4).collect::<Vec<_>>()
            });
            for (n, shape) in shapes.iter().enumerate() {
                assert!(shape.contains(&255) && shape.contains(&0));
                assert!(!shapes[..n].contains(shape), "{size}: {n}");
            }
        }
    }

    #[test]
    fn straight_edges_are_not_blurred() {
        for size in [16, 20, 24, 32] {
            let pixels = Paused.pixels(size);
            assert!(
                pixels
                    .iter()
                    .skip(3)
                    .step_by(4)
                    .all(|o| [0, 255].contains(o))
            );
        }
    }
}
