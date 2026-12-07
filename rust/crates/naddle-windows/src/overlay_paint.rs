//! Draws what the overlay shows (dot, message and panel) into bitmaps, so that it can also be
//! looked at without a screen: `naddle-doctor overlay`. Flat, in the colours of the app.

use crate::CapabilityError;
use crate::overlay::OverlayView;
use crate::thumbnail::write_picture;
use crate::tray::{MenuLine, TrayAction, TrayView, wide};
use crate::tray_icon::TrayIcon;
use naddle_core::{Corner, HotkeyAction, OverlaySettings};
use std::path::Path;
use windows::Win32::Graphics::Imaging::GUID_ContainerFormatPng;
use windows_sys::Win32::Foundation::RECT;
use windows_sys::Win32::Graphics::Gdi::{
    BITMAPINFO, BitBlt, CLEARTYPE_QUALITY, CombineRgn, CreateCompatibleDC, CreateDIBSection,
    CreateFontW, CreateRectRgn, DEFAULT_CHARSET, DIB_RGB_COLORS, DRAW_TEXT_FORMAT, DT_CALCRECT,
    DT_END_ELLIPSIS, DT_LEFT, DT_NOPREFIX, DT_RIGHT, DT_SINGLELINE, DT_VCENTER, DT_WORDBREAK,
    DeleteDC, DeleteObject, DrawTextW, GdiFlush, HBITMAP, HDC, HGDIOBJ, HRGN, OffsetRgn, RGN_OR,
    SRCCOPY, SelectClipRgn, SelectObject, SetBkMode, SetTextColor, TRANSPARENT,
};

/// Red, green and blue.
type Colour = [u8; 3];
const EDGE: Colour = [0x0c, 0x11, 0x19];
const SURFACE: Colour = [0x12, 0x19, 0x25];
const RAISED: Colour = [0x1a, 0x23, 0x32];
const LINE: Colour = [0x26, 0x32, 0x46];
/// The outline of what can be used, and the slider's groove.
const STRONG_LINE: Colour = [0x3a, 0x49, 0x61];
const TEXT: Colour = [0xe3, 0xe8, 0xf0];
const MUTED: Colour = [0x8d, 0x9b, 0xb0];
const DISABLED: Colour = [0x5d, 0x69, 0x7b];
const ACCENT: Colour = [0x4f, 0xd0, 0x8a];

// Sizes in pixels at 100 %.
const PANEL_WIDTH: f32 = 310.0;
const PANEL_PADDING: f32 = 16.0;
/// The panel's distance from the edges of the display.
pub(crate) const PANEL_INSET: f32 = 8.0;
/// Where the text beside the panel's state begins.
const STATE_INDENT: f32 = 26.0;
const BUTTON: f32 = 32.0;
const RADIUS: f32 = 5.0;
const THUMB: f32 = 12.0;
/// The state's sign in the dot and in the message.
const SIGN: f32 = 10.0;
/// From the edges of the display to the sign, in both: the message opens beside a sign that stays
/// where it is.
const SIGN_INSET: f32 = 20.0;
const DOT_RIM: f32 = 2.0;
const MESSAGE_PADDING: f32 = 12.0;
const MESSAGE_TEXT_WIDTH: f32 = 280.0;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct Area {
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
}

impl Area {
    fn of(width: i32, height: i32) -> Self {
        Self {
            x: 0,
            y: 0,
            width,
            height,
        }
    }

    pub fn contains(&self, x: i32, y: i32) -> bool {
        (self.x..self.x + self.width).contains(&x) && (self.y..self.y + self.height).contains(&y)
    }

    fn inset(&self, by: i32) -> Self {
        Self {
            x: self.x + by,
            y: self.y + by,
            width: self.width - 2 * by,
            height: self.height - 2 * by,
        }
    }

    fn without_left(&self, by: i32) -> Self {
        Self {
            x: self.x + by,
            width: self.width - by,
            ..*self
        }
    }
}

/// Where something of this size goes in a corner of `display`, `inset` pixels from its edges.
pub(crate) fn in_corner(
    corner: Corner,
    display: Area,
    (width, height): (i32, i32),
    inset: i32,
) -> Area {
    let top = matches!(corner, Corner::TopLeft | Corner::TopRight);
    let right = display.width - width - inset;
    let bottom = display.height - height - inset;
    Area {
        x: display.x + if on_the_left(corner) { inset } else { right },
        y: display.y + if top { inset } else { bottom },
        width,
        height,
    }
}

fn on_the_left(corner: Corner) -> bool {
    matches!(corner, Corner::TopLeft | Corner::BottomLeft)
}

fn pixels(size: f32, scale: f32) -> i32 {
    (size * scale).round() as i32
}

#[derive(Clone, Copy)]
struct Font {
    size: f32,
    weight: i32,
    scale: f32,
}

impl Font {
    fn normal(scale: f32) -> Self {
        Self {
            size: 14.0,
            weight: 400,
            scale,
        }
    }

    fn small(scale: f32) -> Self {
        Self {
            size: 12.5,
            ..Self::normal(scale)
        }
    }

    fn state(scale: f32) -> Self {
        Self {
            size: 15.0,
            weight: 600,
            scale,
        }
    }
}

/// A bitmap in memory. If Windows has no room for it, drawing into it does nothing.
pub(crate) struct Canvas {
    dc: HDC,
    bitmap: HBITMAP,
    before: HGDIOBJ,
    bits: *mut u32,
    pub width: i32,
    pub height: i32,
}

impl Canvas {
    pub fn new(width: i32, height: i32, colour: Colour) -> Self {
        let (width, height) = (width.max(1), height.max(1));
        // SAFETY: an all-zero BITMAPINFO is valid, and the header describes 32-bit pixels with the
        // top row first. The handles are freed in `drop`.
        let mut canvas = unsafe {
            let dc = CreateCompatibleDC(std::ptr::null_mut());
            let mut info: BITMAPINFO = std::mem::zeroed();
            info.bmiHeader.biSize = size_of_val(&info.bmiHeader) as u32;
            info.bmiHeader.biWidth = width;
            info.bmiHeader.biHeight = -height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            let mut bits = std::ptr::null_mut();
            let none = std::ptr::null_mut();
            let bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &mut bits, none, 0);
            SetBkMode(dc, TRANSPARENT as i32);
            Self {
                dc,
                bitmap,
                before: SelectObject(dc, bitmap),
                bits: bits.cast(),
                width,
                height,
            }
        };
        let [red, green, blue] = colour;
        canvas
            .pixels()
            .fill(u32::from_be_bytes([0, red, green, blue]));
        canvas
    }

    /// Rows from the top; each pixel is 0x00RRGGBB.
    fn pixels(&mut self) -> &mut [u32] {
        if self.bits.is_null() {
            return &mut [];
        }
        // SAFETY: the bitmap has this many pixels and lives as long as `self`. Text that is still
        // to be drawn is drawn first.
        unsafe {
            GdiFlush();
            std::slice::from_raw_parts_mut(self.bits, (self.width * self.height) as usize)
        }
    }

    /// Lays `colour` over the area, as far as `opacity` (0 to 1) says for each pixel of it.
    fn cover(&mut self, area: Area, colour: Colour, opacity: impl Fn(i32, i32) -> f32) {
        let (width, height) = (self.width, self.height);
        let pixels = self.pixels();
        if pixels.is_empty() {
            return;
        }
        for y in area.y.max(0)..(area.y + area.height).min(height) {
            for x in area.x.max(0)..(area.x + area.width).min(width) {
                let pixel = &mut pixels[(y * width + x) as usize];
                let opacity = opacity(x - area.x, y - area.y);
                let mut mixed = pixel.to_be_bytes();
                for (under, over) in mixed[1..].iter_mut().zip(colour) {
                    let (from, to) = (f32::from(*under), f32::from(over));
                    *under = (from + (to - from) * opacity).round() as u8;
                }
                *pixel = u32::from_be_bytes(mixed);
            }
        }
    }

    /// A box with round corners and smooth edges.
    fn rounded(&mut self, area: Area, radius: i32, colour: Colour) {
        let (half_width, half_height) = (area.width as f32 / 2.0, area.height as f32 / 2.0);
        let radius = (radius as f32).min(half_width).min(half_height).max(0.5);
        // How far the middle of a pixel is into the corner, along one side.
        let into = |at: i32, half: f32| ((at as f32 + 0.5 - half).abs() - half + radius).max(0.0);
        self.cover(area, colour, |x, y| {
            let distance = into(x, half_width).hypot(into(y, half_height));
            (radius - distance + 0.5).clamp(0.0, 1.0)
        });
    }

    fn sign(&mut self, icon: TrayIcon, x: i32, y: i32, size: i32) {
        let shape = icon.pixels(size as usize);
        let area = Area {
            x,
            y,
            width: size,
            height: size,
        };
        let colour = [shape[2], shape[1], shape[0]];
        self.cover(area, colour, |x, y| {
            f32::from(shape[((y * size + x) * 4 + 3) as usize]) / 255.0
        });
    }

    /// Draws text, or with `DT_CALCRECT` only measures it. Returns the width and height it takes.
    fn text(
        &self,
        area: Area,
        text: &str,
        font: Font,
        [red, green, blue]: Colour,
        format: DRAW_TEXT_FORMAT,
    ) -> (i32, i32) {
        let (mut text, name) = (wide(text), wide("Segoe UI"));
        let mut place = RECT {
            left: area.x,
            top: area.y,
            right: area.x + area.width,
            bottom: area.y + area.height,
        };
        // SAFETY: the strings are NUL-terminated and outlive the calls; the font is taken out of
        // use before it is freed.
        unsafe {
            let font = CreateFontW(
                -pixels(font.size, font.scale),
                0,
                0,
                0,
                font.weight,
                0,
                0,
                0,
                DEFAULT_CHARSET as u32,
                0,
                0,
                CLEARTYPE_QUALITY as u32,
                0,
                name.as_ptr(),
            );
            let before = SelectObject(self.dc, font);
            SetTextColor(self.dc, u32::from_le_bytes([red, green, blue, 0]));
            DrawTextW(
                self.dc,
                text.as_mut_ptr(),
                -1,
                &mut place,
                format | DT_NOPREFIX,
            );
            SelectObject(self.dc, before);
            DeleteObject(font);
        }
        (place.right - place.left, place.bottom - place.top)
    }

    /// One line in the middle of the area, ending in "..." if it is too long.
    fn line(&self, area: Area, text: &str, font: Font, colour: Colour, side: DRAW_TEXT_FORMAT) {
        let format = side | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
        self.text(area, text, font, colour, format);
    }

    pub fn copy_to(&self, target: HDC, x: i32, y: i32) {
        let (width, height) = (self.width, self.height);
        // SAFETY: both contexts are alive, and the size is that of this bitmap.
        unsafe { BitBlt(target, x, y, width, height, self.dc, 0, 0, SRCCOPY) };
    }
}

#[cfg(test)]
impl Canvas {
    pub fn dc(&self) -> HDC {
        self.dc
    }

    pub fn same(&mut self, other: &mut Self) -> bool {
        self.pixels() == other.pixels()
    }
}

impl Drop for Canvas {
    fn drop(&mut self) {
        // SAFETY: frees what `new` made, after taking it out of use.
        unsafe {
            SelectObject(self.dc, self.before);
            DeleteObject(self.bitmap);
            DeleteDC(self.dc);
        }
    }
}

/// The width and height of text in lines of at most `width`.
fn measure(text: &str, font: Font, width: i32) -> (i32, i32) {
    let format = DT_CALCRECT | DT_WORDBREAK;
    Canvas::new(1, 1, SURFACE).text(Area::of(width, 0), text, font, TEXT, format)
}

/// "REC 12:34", or "REC 1:02:03" from the first hour.
pub(crate) fn rec_label(seconds: u32) -> String {
    let (hours, minutes, seconds) = (seconds / 3600, seconds / 60 % 60, seconds % 60);
    if hours > 0 {
        format!("REC {hours}:{minutes:02}:{seconds:02}")
    } else {
        format!("REC {minutes}:{seconds:02}")
    }
}

/// The sign on a dark disc, which keeps it visible on a bright picture. The window is cut to the
/// disc. The number is its distance from the edges of the display.
pub(crate) fn dot(icon: TrayIcon, scale: f32) -> (Canvas, i32) {
    let (sign, rim) = (pixels(SIGN, scale), pixels(DOT_RIM, scale));
    let mut canvas = Canvas::new(sign + 2 * rim, sign + 2 * rim, EDGE);
    canvas.sign(icon, rim, rim, sign);
    (canvas, pixels(SIGN_INSET, scale) - rim)
}

/// The round shape of the dot's window, row by row: the ellipses of Windows have a bump on each side.
/// Whoever takes it frees it.
pub(crate) fn disc(size: i32) -> HRGN {
    let radius = size as f32 / 2.0;
    // SAFETY: each row is freed once it is part of the whole.
    unsafe {
        let whole = CreateRectRgn(0, 0, 0, 0);
        for y in 0..size {
            let up = y as f32 + 0.5 - radius;
            let left = (radius - (radius * radius - up * up).sqrt()).round() as i32;
            let row = CreateRectRgn(left, y, size - left, y + 1);
            CombineRgn(whole, whole, row, RGN_OR);
            DeleteObject(row);
        }
        whole
    }
}

/// The sign with the text beside it, towards the middle of the display. The number is its distance
/// from the edges.
pub(crate) fn message_box(icon: TrayIcon, text: &str, corner: Corner, scale: f32) -> (Canvas, i32) {
    let px = |size| pixels(size, scale);
    let (sign, padding, gap) = (px(SIGN), px(MESSAGE_PADDING), px(8.0));
    let font = Font::normal(scale);
    let (text_width, text_height) = measure(text, font, px(MESSAGE_TEXT_WIDTH));
    let width = 2 * padding + sign + gap + text_width;
    let height = (text_height + 2 * px(8.0)).max(sign + 2 * padding);
    let mut canvas = background(width, height, scale);
    let at = in_corner(corner, Area::of(width, height), (sign, sign), padding);
    canvas.sign(icon, at.x, at.y, sign);
    let beside = if on_the_left(corner) { sign + gap } else { 0 };
    let place = Area {
        x: padding + beside,
        // Level with the sign: most letters sit low in their line.
        y: (height - text_height) / 2 - px(1.0),
        width: text_width,
        height: text_height,
    };
    canvas.text(place, text, font, TEXT, DT_LEFT | DT_WORDBREAK);
    (canvas, px(SIGN_INSET) - padding)
}

/// The empty box behind the message and the panel.
pub(crate) fn background(width: i32, height: i32, scale: f32) -> Canvas {
    let mut canvas = Canvas::new(width, height, STRONG_LINE);
    let inside = Area::of(width, height).inset(pixels(1.0, scale));
    canvas.rounded(inside, 0, SURFACE);
    canvas
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum Kind {
    State(TrayIcon),
    /// One quiet line under the state.
    Source,
    /// Quiet text over as many lines as it needs.
    Note,
    Label,
    Button {
        /// The hotkey that does the same.
        key: String,
        /// `None` while it cannot be used.
        action: Option<TrayAction>,
    },
    /// The volume in percent. The item's text is the name of the channel.
    Slider(u16),
    /// The number beside the slider that comes before it.
    Percent,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct Item {
    pub kind: Kind,
    pub text: String,
    pub area: Area,
}

pub(crate) struct Layout {
    /// From top to bottom, which is also the order of the Tab key.
    pub items: Vec<Item>,
    pub width: i32,
    pub height: i32,
    /// Smaller than asked for if the panel would be too high otherwise.
    pub scale: f32,
}

/// The panel, at most `room` pixels high. A message takes the place of the game's name.
pub(crate) fn layout(view: &TrayView, message: Option<&str>, scale: f32, room: i32) -> Layout {
    let mut layout = layout_at(view, message, scale);
    // Rounding can leave it a few pixels too high the first time.
    for _ in 0..4 {
        if layout.height <= room {
            break;
        }
        layout = layout_at(
            view,
            message,
            layout.scale * room as f32 / layout.height as f32,
        );
    }
    layout
}

fn layout_at(view: &TrayView, message: Option<&str>, scale: f32) -> Layout {
    let px = |size| pixels(size, scale);
    let (left, width) = (px(PANEL_PADDING), px(PANEL_WIDTH - 2.0 * PANEL_PADDING));
    let mut items = Vec::new();
    let mut add = |kind, text: &str, x, y, width, height| {
        let area = Area {
            x,
            y,
            width,
            height,
        };
        let text = text.into();
        items.push(Item { kind, text, area });
    };
    let (source, channels) = match &view.overlay {
        Some(overlay) => (overlay.source.as_str(), &overlay.channels[..]),
        None => ("", &[][..]),
    };

    let mut y = px(14.0);
    let state = Kind::State(view.icon);
    add(state, &view.state, left, y, width, px(22.0));
    y += px(22.0);
    let (at, rest) = (left + px(STATE_INDENT), width - px(STATE_INDENT));
    let second = message.unwrap_or(source);
    add(Kind::Source, second, at, y, rest, px(18.0));
    y += px(18.0);

    // What the tray menu offers, except what has no place over a game. Its first line is the state.
    let mut gap = true;
    let mut open = None;
    for line in view.menu.iter().skip(1) {
        match line {
            MenuLine::Separator => gap = true,
            MenuLine::Item {
                action: Some(TrayAction::OpenClips | TrayAction::Quit),
                ..
            } => {}
            MenuLine::Item {
                label,
                action: Some(TrayAction::OpenStudio),
            } => open = Some(label),
            MenuLine::Item { label, action } => {
                y += px(if std::mem::take(&mut gap) { 12.0 } else { 4.0 });
                let (text, key) = label.split_once('\t').unwrap_or((label, ""));
                let kind = Kind::Button {
                    key: key.into(),
                    action: action.clone(),
                };
                add(kind, text, left, y, width, px(BUTTON));
                y += px(BUTTON);
            }
        }
    }

    y += px(14.0);
    let note = if channels.is_empty() {
        "To change volumes here, add your own sound channels in Naddle."
    } else {
        "Volume in your clips"
    };
    let (_, height) = measure(note, Font::small(scale), width);
    add(Kind::Note, note, left, y, width, height);
    y += height + px(2.0);
    for (name, percent) in channels {
        let (height, space) = (px(28.0), px(6.0));
        let (named, number) = (px(88.0), px(38.0));
        let slider = width - named - number - 2 * space;
        add(Kind::Label, name, left, y, named, height);
        let at = left + named + space;
        add(Kind::Slider(*percent), name, at, y, slider, height);
        let (at, percent) = (at + slider + space, format!("{percent}%"));
        add(Kind::Percent, &percent, at, y, number, height);
        y += height;
    }

    if let Some(label) = open {
        y += px(10.0);
        let kind = Kind::Button {
            key: String::new(),
            action: Some(TrayAction::OpenStudio),
        };
        add(kind, label, left, y, width, px(BUTTON));
        y += px(BUTTON);
    }
    Layout {
        items,
        width: px(PANEL_WIDTH),
        height: y + px(PANEL_PADDING),
        scale,
    }
}

/// Whether the text fits under the state, where the open panel shows messages.
pub(crate) fn fits_panel(text: &str, scale: f32) -> bool {
    let room = pixels(PANEL_WIDTH - 2.0 * PANEL_PADDING - STATE_INDENT, scale);
    measure(text, Font::small(scale), i32::from(i16::MAX)).0 <= room
}

/// The thumb of a slider of this size, where Windows looks for the mouse: the real thumb is as high as
/// the slider and half as wide as it is high.
pub(crate) fn thumb(slider: Area, percent: u16, scale: f32) -> Area {
    let (size, end) = (pixels(THUMB, scale), 3 + slider.height / 2);
    let way = (slider.width - 2 * end) * i32::from(percent) / 200;
    Area {
        x: end + way - size / 2,
        y: (slider.height - size) / 2,
        width: size,
        height: size,
    }
}

#[derive(Clone, Copy, Default)]
pub(crate) struct Look {
    pub focused: bool,
    pub pressed: bool,
}

/// One part of the panel, as large as its area.
pub(crate) fn draw(item: &Item, look: Look, scale: f32) -> Canvas {
    let whole = Area::of(item.area.width, item.area.height);
    let mut canvas = Canvas::new(whole.width, whole.height, SURFACE);
    let px = |size| pixels(size, scale);
    let (normal, small) = (Font::normal(scale), Font::small(scale));
    let outline = px(if look.focused { 2.0 } else { 1.0 });
    match &item.kind {
        Kind::State(icon) => {
            let size = px(16.0);
            canvas.sign(*icon, 0, (whole.height - size) / 2, size);
            let beside = whole.without_left(px(STATE_INDENT));
            canvas.line(beside, &item.text, Font::state(scale), TEXT, DT_LEFT);
        }
        Kind::Source => canvas.line(whole, &item.text, small, MUTED, DT_LEFT),
        Kind::Note => {
            canvas.text(whole, &item.text, small, MUTED, DT_LEFT | DT_WORDBREAK);
        }
        Kind::Label => canvas.line(whole, &item.text, normal, TEXT, DT_LEFT),
        Kind::Percent => canvas.line(whole, &item.text, small, MUTED, DT_RIGHT),
        Kind::Button { key, action } => {
            let (border, text, quiet) = match (look.focused, action) {
                (true, _) => (ACCENT, TEXT, MUTED),
                (false, Some(_)) => (STRONG_LINE, TEXT, MUTED),
                (false, None) => (LINE, DISABLED, DISABLED),
            };
            let fill = if look.pressed { LINE } else { RAISED };
            canvas.rounded(whole, px(RADIUS), border);
            canvas.rounded(whole.inset(outline), px(RADIUS) - outline, fill);
            let inside = whole.without_left(px(12.0));
            let inside = Area {
                width: inside.width - px(12.0),
                ..inside
            };
            canvas.line(inside, &item.text, normal, text, DT_LEFT);
            canvas.line(inside, key, small, quiet, DT_RIGHT);
        }
        Kind::Slider(percent) => {
            if look.focused {
                canvas.rounded(whole, px(RADIUS), ACCENT);
                canvas.rounded(whole.inset(outline), px(RADIUS) - outline, SURFACE);
            }
            let [first, knob, last] = [0, *percent, 200].map(|at| thumb(whole, at, scale));
            let thick = px(4.0);
            let groove = Area {
                x: first.x,
                y: (whole.height - thick) / 2,
                width: last.x + last.width - first.x,
                height: thick,
            };
            canvas.rounded(groove, thick / 2, STRONG_LINE);
            let part = Area {
                width: knob.x - first.x + knob.width / 2,
                ..groove
            };
            canvas.rounded(part, thick / 2, ACCENT);
            canvas.rounded(knob, knob.width / 2, TEXT);
        }
    }
    canvas
}

/// Draws everything the overlay can show at 100 and 150 %, on a dark and on a bright picture, and
/// writes it as a PNG. Nothing appears on the screen.
pub fn write_overlay_sheet(path: &Path) -> Result<(), CapabilityError> {
    let scales = [1.0, 1.5];
    let grounds = [[0x1c, 0x1f, 0x1a], [0xd6, 0xde, 0xe4]];
    let cell = |scale| (pixels(1016.0, scale), pixels(664.0, scale));
    let width = cell(scales[1]).0;
    let height: i32 = scales.iter().map(|&scale| cell(scale).1).sum();
    let mut sheet = Canvas::new(2 * width, height, grounds[0]);
    let bright = Area {
        x: width,
        ..Area::of(width, height)
    };
    sheet.rounded(bright, 0, grounds[1]);
    for x in [0, width] {
        let mut y = 0;
        for scale in scales {
            draw_examples(&sheet, x, y, scale);
            y += cell(scale).1;
        }
    }
    let bytes: Vec<u8> = sheet
        .pixels()
        .iter()
        .flat_map(|p| p.to_le_bytes())
        .collect();
    let size = (sheet.width as u32, sheet.height as u32);
    write_picture(&bytes, size, size, &GUID_ContainerFormatPng, path)
}

fn draw_examples(sheet: &Canvas, left: i32, top: i32, scale: f32) {
    use TrayIcon::{Attention, Idle, Paused, Ready, Recording};
    let px = |size| pixels(size, scale);
    for (n, icon) in (0..).zip([Ready, Recording, Attention, Paused, Idle]) {
        let (dot, _) = dot(icon, scale);
        let (x, y) = (left + px(16.0) + n * px(24.0), top + px(16.0));
        // SAFETY: cuts the copy to the disc, as the window is, and then no longer.
        unsafe {
            let disc = disc(dot.width);
            OffsetRgn(disc, x, y);
            SelectClipRgn(sheet.dc, disc);
            dot.copy_to(sheet.dc, x, y);
            SelectClipRgn(sheet.dc, std::ptr::null_mut());
            DeleteObject(disc);
        }
    }
    let mut y = top + px(44.0);
    let messages = [
        (Ready, "Clip saved, last 60 seconds", Corner::TopRight),
        (Ready, "Marker added", Corner::TopLeft),
        (Recording, "Recording started", Corner::TopRight),
        (Recording, "REC 12:34", Corner::TopRight),
        (
            Attention,
            "Recording paused because the disk is nearly full. Free space is below the reserve. No \
             clips were deleted.",
            Corner::TopRight,
        ),
    ];
    for (icon, text, corner) in messages {
        let (message, _) = message_box(icon, text, corner, scale);
        message.copy_to(sheet.dc, left + px(16.0), y);
        y += message.height + px(8.0);
    }
    let run = |label: &str, action, on: bool| MenuLine::Item {
        label: label.into(),
        action: on.then_some(TrayAction::Run(action)),
    };
    let view = |icon, state: &str, works, channels: &[(&str, u16)]| TrayView {
        icon,
        state: state.into(),
        tip: String::new(),
        menu: vec![
            MenuLine::Separator,
            run(
                "Save last 30 seconds\tCtrl+Shift+F8",
                HotkeyAction::SaveReplay { seconds: 30 },
                works,
            ),
            run(
                "Save last 2 minutes\tCtrl+Shift+F10",
                HotkeyAction::SaveReplay { seconds: 120 },
                works,
            ),
            MenuLine::Separator,
            run("Start recording", HotkeyAction::ToggleRecording, works),
            run("Pause", HotkeyAction::PauseResume, true),
            MenuLine::Item {
                label: "Open Naddle".into(),
                action: Some(TrayAction::OpenStudio),
            },
        ],
        overlay: Some(OverlayView {
            game: 0,
            settings: OverlaySettings::default(),
            source: "Half-Life 2".into(),
            recording_seconds: None,
            channels: channels
                .iter()
                .map(|&(name, volume)| (name.into(), volume))
                .collect(),
        }),
    };
    let own = [("Game", 100), ("Voice chat", 140), ("Microphone", 0)];
    // Skips the state, which is the menu's first line.
    let with_state = |mut view: TrayView| {
        view.menu.insert(0, run("", HotkeyAction::Marker, false));
        view
    };
    let ready = with_state(view(Ready, "Replay ready", true, &own));
    let paused = with_state(view(Attention, "Needs attention", false, &[]));
    let panels = [
        (&ready, Some("Clip saved, last 30 seconds"), 1, 16.0, 260.0),
        (&ready, None, 0, 353.0, 16.0),
        (&paused, None, 0, 690.0, 16.0),
    ];
    for (view, message, focus, x, y) in panels {
        let panel = layout(view, message, scale, i32::MAX);
        let (x, y) = (left + px(x), top + px(y));
        background(panel.width, panel.height, scale).copy_to(sheet.dc, x, y);
        for (index, item) in panel.items.iter().enumerate() {
            let slider = matches!(item.kind, Kind::Slider(140));
            let look = Look {
                focused: index == focus + 1 || (focus == 0 && slider),
                pressed: false,
            };
            draw(item, look, scale).copy_to(sheet.dc, x + item.area.x, y + item.area.y);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SCALES: [f32; 5] = [1.0, 1.25, 1.5, 1.75, 2.0];
    const CORNERS: [Corner; 4] = [
        Corner::TopLeft,
        Corner::TopRight,
        Corner::BottomLeft,
        Corner::BottomRight,
    ];

    fn inside(inner: Area, outer: Area) -> bool {
        inner.width > 0
            && inner.height > 0
            && outer.contains(inner.x, inner.y)
            && outer.contains(inner.x + inner.width - 1, inner.y + inner.height - 1)
    }

    #[test]
    fn everything_stays_in_its_corner_of_the_games_display() {
        // The second display is to the left of and above the first.
        for (x, y) in [(0, 0), (-1920, -300)] {
            let display = Area {
                x,
                y,
                width: 1920,
                height: 1080,
            };
            for (scale, corner) in SCALES.iter().flat_map(|s| CORNERS.map(|c| (*s, c))) {
                let long = "Recording paused because the disk is nearly full. ".repeat(3);
                let (dot, dot_inset) = dot(TrayIcon::Ready, scale);
                let (message, message_inset) = message_box(TrayIcon::Ready, &long, corner, scale);
                for (canvas, inset) in [(&dot, dot_inset), (&message, message_inset)] {
                    let size = (canvas.width, canvas.height);
                    let at = in_corner(corner, display, size, inset);
                    assert!(inset > 0 && inside(at, display), "{corner:?} {scale}");
                    // Never over the middle of the screen.
                    assert!(!at.contains(x + 960, y + 540));
                    assert_eq!(at.x < x + 960, on_the_left(corner));
                }
            }
        }
    }

    #[test]
    fn the_timer_reads_minutes_and_seconds_and_hours_from_the_first() {
        assert_eq!(rec_label(0), "REC 0:00");
        assert_eq!(rec_label(754), "REC 12:34");
        assert_eq!(rec_label(3723), "REC 1:02:03");
    }

    #[test]
    fn the_timer_box_stays_in_its_corner_and_keeps_the_dots_sign_in_place() {
        for scale in SCALES {
            let (dot, dot_inset) = dot(TrayIcon::Recording, scale);
            for text in [rec_label(59), rec_label(36_000 + 754)] {
                for corner in [Corner::TopLeft, Corner::TopRight, Corner::BottomLeft] {
                    let (rec, inset) = message_box(TrayIcon::Recording, &text, corner, scale);
                    assert!(rec.width > dot.width && rec.height >= dot.height);
                    assert_eq!(
                        inset + pixels(MESSAGE_PADDING, scale),
                        dot_inset + (dot.width - pixels(SIGN, scale)) / 2
                    );
                }
            }
        }
    }

    #[test]
    fn the_message_opens_around_the_dot_without_moving_its_sign() {
        for scale in SCALES {
            let (dot, dot_inset) = dot(TrayIcon::Ready, scale);
            let (_, message_inset) =
                message_box(TrayIcon::Ready, "Marker added", Corner::TopLeft, scale);
            let sign = dot_inset + (dot.width - pixels(SIGN, scale)) / 2;
            assert_eq!(sign, message_inset + pixels(MESSAGE_PADDING, scale));
        }
    }

    #[test]
    fn a_panel_with_many_channels_still_fits_the_display() {
        let view = TrayView {
            state: "Replay ready".into(),
            overlay: Some(OverlayView {
                game: 0,
                settings: OverlaySettings::default(),
                source: "Game".into(),
                recording_seconds: None,
                channels: (0..20).map(|n| (format!("Channel {n}"), 100)).collect(),
            }),
            ..TrayView::default()
        };
        for scale in SCALES {
            let panel = layout(&view, None, scale, 700);
            assert!(panel.height <= 700, "{} at {scale}", panel.height);
            let whole = Area::of(panel.width, panel.height);
            assert!(panel.items.iter().all(|item| inside(item.area, whole)));
            assert!(
                panel
                    .items
                    .windows(2)
                    .all(|two| two[0].area.y <= two[1].area.y)
            );
        }
        assert!(fits_panel("Clip saved, last 60 seconds", 1.0));
        assert!(!fits_panel(&"The disk is nearly full. ".repeat(5), 1.0));
    }
}
