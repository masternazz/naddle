//! The on-screen overlay: a badge (the dot or a message) that cannot be focused, and a panel behind
//! a hotkey. What it may and may not do is in `docs/v3/OVERLAY.md`.
//!
//! These are ordinary solid windows of this process, on the tray thread. They follow the tray's
//! view, which arrives twice a second, so nothing runs for them in between. Without the overlay in
//! the view none of them exists.

use crate::foreground::{fills_monitor, panel_closes, panel_opens};
use crate::overlay_paint::{
    Area, Canvas, Item, Kind, Layout, Look, PANEL_INSET, background, disc, dot, draw, fits_panel,
    in_corner, layout, message_box, rec_label,
};
use crate::tray::{ShellEvent, TrayView, act, emit, wide};
use crate::tray_icon::TrayIcon;
use naddle_core::{Corner, OverlaySettings};
use std::cell::{Cell, RefCell};
use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, POINT, WPARAM};
use windows_sys::Win32::Graphics::Gdi::{
    BeginPaint, EndPaint, GetMonitorInfoW, InvalidateRect, MONITOR_DEFAULTTONEAREST, MONITORINFO,
    MonitorFromWindow, PAINTSTRUCT, SetWindowRgn, UpdateWindow,
};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::System::Registry::{HKEY_CURRENT_USER, RRF_RT_REG_DWORD, RegGetValueW};
use windows_sys::Win32::System::SystemServices::{SS_NOPREFIX, SS_OWNERDRAW};
use windows_sys::Win32::UI::Controls::{
    CDDS_PREPAINT, CDRF_DODEFAULT, CDRF_SKIPDEFAULT, DRAWITEMSTRUCT, ICC_BAR_CLASSES,
    INITCOMMONCONTROLSEX, InitCommonControlsEx, NM_CUSTOMDRAW, NMCUSTOMDRAW, ODS_FOCUS,
    ODS_SELECTED, TBM_SETLINESIZE, TBM_SETPAGESIZE, TBM_SETPOS, TBM_SETRANGEMAX,
    TBM_SETTHUMBLENGTH, TBS_FIXEDLENGTH, TBS_NOTICKS, TRACKBAR_CLASSW,
};
use windows_sys::Win32::UI::HiDpi::{GetDpiForMonitor, MDT_EFFECTIVE_DPI};
use windows_sys::Win32::UI::Input::KeyboardAndMouse::{EnableWindow, GetFocus, SetFocus};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    BN_CLICKED, BS_OWNERDRAW, CreateWindowExW, DC_HASDEFID, DM_GETDEFID, DefWindowProcW,
    DestroyWindow, GetCursorPos, GetDlgCtrlID, GetForegroundWindow, GetNextDlgTabItem,
    HTTRANSPARENT, HWND_TOPMOST, IDC_ARROW, IDCANCEL, IsDialogMessageW, IsIconic, IsWindowVisible,
    KillTimer, LoadCursorW, MA_NOACTIVATE, MSG, PostMessageW, RegisterClassW, SW_HIDE,
    SWP_NOACTIVATE, SWP_SHOWWINDOW, SendMessageW, SetForegroundWindow, SetTimer, SetWindowPos,
    SetWindowTextW, ShowWindow, WA_INACTIVE, WM_ACTIVATE, WM_APP, WM_CLOSE, WM_COMMAND,
    WM_DPICHANGED, WM_DRAWITEM, WM_ERASEBKGND, WM_HSCROLL, WM_MOUSEACTIVATE, WM_NCHITTEST,
    WM_NOTIFY, WM_PAINT, WM_TIMER, WM_USER, WNDCLASSW, WNDPROC, WS_CHILD, WS_CLIPCHILDREN,
    WS_DISABLED, WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, WS_EX_TOPMOST, WS_GROUP, WS_POPUP, WS_TABSTOP,
    WS_VISIBLE,
};

const BADGE_CLASS: &str = "NaddleOverlay";
const PANEL_CLASS: &str = "NaddlePanel";
/// Ends a message.
const MESSAGE_TIMER: usize = 1;
/// Saves a volume once it has stopped changing.
const VOLUME_TIMER: usize = 2;
const VOLUME_DELAY_MS: u32 = 250;
/// The same steps as in Studio's mixer.
const VOLUME_STEP: i32 = 5;
const LOUDEST: LPARAM = 200;
/// Asks a slider for its position. `windows-sys` leaves it out.
const TBM_GETPOS: u32 = WM_USER;
/// The panel is no longer the active window.
const LEAVE_MESSAGE: u32 = WM_APP + 1;
/// The panel's controls are numbered from here, in the order of the layout.
const FIRST_CONTROL: i32 = 100;

/// What the overlay shows besides the tray's own state and menu.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OverlayView {
    /// The window being recorded. The overlay is on its display, and only while it can be seen.
    pub game: isize,
    pub settings: OverlaySettings,
    pub source: String,
    /// Seconds of a running session recording, which the dot then counts as "REC 12:34".
    pub recording_seconds: Option<u32>,
    /// Name and volume of the user's own channels.
    pub channels: Vec<(String, u16)>,
}

/// Where the game is, and how large things must be there.
#[derive(Clone, Copy, Debug, PartialEq)]
struct Spot {
    display: Area,
    /// The display's scale.
    scale: f32,
    /// The same with the Windows setting for larger text.
    text_scale: f32,
}

/// What the badge shows. While this stays the same, the window is left alone.
#[derive(Clone, Debug, PartialEq)]
struct Shown {
    spot: Spot,
    /// A game that comes to the front can put itself above the badge.
    in_front: bool,
    corner: Corner,
    icon: TrayIcon,
    message: Option<String>,
}

/// The window with the dot or the message.
struct Badge {
    window: HWND,
    visible: bool,
    /// What was drawn last, its picture and its place.
    drawn: Option<(Shown, Canvas, Area)>,
}

struct Panel {
    window: HWND,
    game: isize,
    spot: Spot,
    layout: Layout,
    /// One for each item of the layout.
    controls: Vec<HWND>,
}

#[derive(Default)]
struct Overlay {
    view: TrayView,
    message: Option<String>,
    badge: Option<Badge>,
    panel: Option<Panel>,
}

thread_local! {
    /// Never borrowed across a call that can send a message, because that comes back here.
    static OVERLAY: RefCell<Overlay> = RefCell::default();
    /// The open panel, or null. Read for every message of the thread.
    static PANEL: Cell<HWND> = const { Cell::new(std::ptr::null_mut()) };
}

/// Takes the tray's new view, and a message to show. True if the message is on the screen, so that
/// it need not be shown in another way.
pub(crate) fn update(view: &TrayView, message: Option<&str>) -> bool {
    let Some(wanted) = &view.overlay else {
        remove();
        return false;
    };
    OVERLAY.with_borrow_mut(|overlay| overlay.view = view.clone());
    let Some(badge) = badge_window() else {
        return false;
    };
    let message = message.filter(|_| wanted.settings.messages);
    if let Some(text) = message {
        OVERLAY.with_borrow_mut(|overlay| overlay.message = Some(text.into()));
        // SAFETY: the window belongs to this thread. A timer that already runs starts again.
        unsafe { SetTimer(badge, MESSAGE_TIMER, reading_time(text), None) };
    }
    refresh() && message.is_some()
}

/// Milliseconds: 2.5 seconds, and more for text that takes longer to read.
fn reading_time(text: &str) -> u32 {
    (text.chars().count() as u32 * 60).clamp(2_500, 8_000)
}

/// Brings the windows in line with the view. True if a message can be seen.
fn refresh() -> bool {
    let (view, message) =
        OVERLAY.with_borrow(|overlay| (overlay.view.clone(), overlay.message.clone()));
    let Some(wanted) = &view.overlay else {
        return false;
    };
    let place = find_spot(wanted.game);
    if !PANEL.get().is_null() {
        // While the panel is open it shows the messages. It closes with its game.
        if let Some((spot, _)) = place
            && refresh_panel(&view, message.as_deref(), spot)
        {
            hide_badge();
            return message.is_some_and(|text| fits_panel(&text, spot.text_scale));
        }
        close_panel();
    }
    let has_message = message.is_some();
    // The dot reads "REC 12:34" while recording, unless a real message is open.
    let shown_text = message.clone().or_else(|| {
        let seconds = wanted
            .recording_seconds
            .filter(|_| view.icon == TrayIcon::Recording)?;
        Some(rec_label(seconds))
    });
    let visible = place
        .filter(|_| has_message || wanted.settings.dot)
        .is_some_and(|(spot, in_front)| {
            show_badge(Shown {
                spot,
                in_front,
                corner: wanted.settings.corner,
                icon: view.icon,
                message: shown_text,
            })
        });
    if !visible {
        hide_badge();
        // Later it would be old news.
        forget_message();
    }
    has_message && visible
}

fn forget_message() {
    OVERLAY.with_borrow_mut(|overlay| overlay.message = None);
}

/// The game's display, and whether the game is in front, which it also is under the panel. `None`
/// while it cannot be seen: it is gone or minimised, or another window is in front on its display.
fn find_spot(game: isize) -> Option<(Spot, bool)> {
    let game = game as HWND;
    // SAFETY: every call accepts any window handle and writes only into the locals given.
    unsafe {
        if IsWindowVisible(game) == 0 || IsIconic(game) != 0 {
            return None;
        }
        let monitor = MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST);
        let front = GetForegroundWindow();
        let in_front = !front.is_null() && (front == game || front == PANEL.get());
        if !in_front
            && !front.is_null()
            && MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST) == monitor
        {
            return None;
        }
        let mut info: MONITORINFO = std::mem::zeroed();
        info.cbSize = size_of::<MONITORINFO>() as u32;
        if GetMonitorInfoW(monitor, &mut info) == 0 {
            return None;
        }
        let (mut dpi, mut same) = (96, 96);
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &mut dpi, &mut same);
        // With a game in a window the taskbar stays free.
        let area = if fills_monitor(windows::Win32::Foundation::HWND(game)) {
            info.rcMonitor
        } else {
            info.rcWork
        };
        let scale = dpi as f32 / 96.0;
        let spot = Spot {
            display: Area {
                x: area.left,
                y: area.top,
                width: area.right - area.left,
                height: area.bottom - area.top,
            },
            scale,
            text_scale: scale * text_size(),
        };
        Some((spot, in_front))
    }
}

/// The Windows setting "Text size", 1 to 2.25.
fn text_size() -> f32 {
    let key = wide(r"Software\Microsoft\Accessibility");
    let name = wide("TextScaleFactor");
    let (mut percent, mut length) = (100u32, size_of::<u32>() as u32);
    // SAFETY: the strings are NUL-terminated, and only a value that fits `percent` is accepted.
    // Without one it stays as it is.
    unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            key.as_ptr(),
            name.as_ptr(),
            RRF_RT_REG_DWORD,
            std::ptr::null_mut(),
            (&raw mut percent).cast(),
            &mut length,
        )
    };
    percent.clamp(100, 225) as f32 / 100.0
}

/// Makes a hidden window above all others.
fn top_window(class: &str, procedure: WNDPROC, style: u32, extended: u32) -> Option<HWND> {
    let (class, title) = (wide(class), wide("Naddle"));
    // SAFETY: the strings are NUL-terminated and outlive the calls, and the procedures have the
    // required signature. Registering a class twice fails harmlessly.
    let window = unsafe {
        let instance = GetModuleHandleW(std::ptr::null());
        let mut definition: WNDCLASSW = std::mem::zeroed();
        definition.lpfnWndProc = procedure;
        definition.hInstance = instance;
        definition.hCursor = LoadCursorW(std::ptr::null_mut(), IDC_ARROW);
        definition.lpszClassName = class.as_ptr();
        RegisterClassW(&definition);
        CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | extended,
            class.as_ptr(),
            title.as_ptr(),
            WS_POPUP | style,
            0,
            0,
            0,
            0,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            instance,
            std::ptr::null(),
        )
    };
    (!window.is_null()).then_some(window)
}

/// Shows a window above the others without giving it the focus.
fn show_at(window: HWND, at: Area) {
    // SAFETY: the window belongs to this thread.
    unsafe {
        SetWindowPos(
            window,
            HWND_TOPMOST,
            at.x,
            at.y,
            at.width,
            at.height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW,
        );
        InvalidateRect(window, std::ptr::null(), 0);
        UpdateWindow(window);
    }
}

/// The badge, which is made hidden when it is first needed.
fn badge_window() -> Option<HWND> {
    let made = OVERLAY.with_borrow(|overlay| Some(overlay.badge.as_ref()?.window));
    if made.is_some() {
        return made;
    }
    let window = top_window(BADGE_CLASS, Some(badge_procedure), 0, WS_EX_NOACTIVATE)?;
    OVERLAY.with_borrow_mut(|overlay| {
        overlay.badge = Some(Badge {
            window,
            visible: false,
            drawn: None,
        });
    });
    Some(window)
}

/// Draws and places the badge, if anything about it changed. False if it stays away because the
/// mouse is where it goes.
fn show_badge(shown: Shown) -> bool {
    let up_to_date = OVERLAY.with_borrow(|overlay| {
        let badge = overlay.badge.as_ref()?;
        let (before, _, at) = badge.drawn.as_ref()?;
        (badge.visible && *before == shown).then_some(*at)
    });
    if let Some(at) = up_to_date {
        return !pointer_in(at);
    }
    let (canvas, inset) = match &shown.message {
        Some(text) => message_box(shown.icon, text, shown.corner, shown.spot.text_scale),
        None => dot(shown.icon, shown.spot.scale),
    };
    let at = in_corner(
        shown.corner,
        shown.spot.display,
        (canvas.width, canvas.height),
        inset,
    );
    if pointer_in(at) {
        return false;
    }
    let round = shown.message.is_none();
    let window = OVERLAY.with_borrow_mut(|overlay| {
        let badge = overlay.badge.as_mut()?;
        badge.drawn = Some((shown, canvas, at));
        badge.visible = true;
        Some(badge.window)
    });
    let Some(window) = window else { return false };
    // SAFETY: the window belongs to this thread and takes the region over.
    unsafe {
        let region = if round {
            disc(at.width)
        } else {
            std::ptr::null_mut()
        };
        SetWindowRgn(window, region, 0);
    }
    show_at(window, at);
    true
}

fn hide_badge() {
    let window = OVERLAY.with_borrow_mut(|overlay| {
        let badge = overlay.badge.as_mut()?;
        std::mem::take(&mut badge.visible).then_some(badge.window)
    });
    if let Some(window) = window {
        // SAFETY: the window belongs to this thread.
        unsafe { ShowWindow(window, SW_HIDE) };
    }
}

fn pointer_in(area: Area) -> bool {
    let mut pointer = POINT { x: 0, y: 0 };
    // SAFETY: writes into the local.
    (unsafe { GetCursorPos(&mut pointer) }) != 0 && area.contains(pointer.x, pointer.y)
}

/// The overlay is switched off or has no game: none of its windows is left.
fn remove() {
    close_panel();
    // The canvas goes with it, and so does the window's timer.
    let overlay = OVERLAY.take();
    if let Some(badge) = overlay.badge {
        // SAFETY: the window belongs to this thread.
        unsafe { DestroyWindow(badge.window) };
    }
}

unsafe extern "system" fn badge_procedure(
    window: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    match message {
        WM_PAINT => {
            // SAFETY: paints this window between the two calls, as Windows asks for.
            unsafe {
                let mut paint: PAINTSTRUCT = std::mem::zeroed();
                let target = BeginPaint(window, &mut paint);
                OVERLAY.with_borrow(|overlay| {
                    let badge = overlay.badge.as_ref();
                    if let Some((_, canvas, _)) = badge.and_then(|badge| badge.drawn.as_ref()) {
                        canvas.copy_to(target, 0, 0);
                    }
                });
                EndPaint(window, &paint);
            }
        }
        WM_ERASEBKGND => return 1,
        // The mouse is on it, and has not been pressed yet. Only a layered window can hand a click
        // on to another program, so the badge goes out of the way instead. The next view after
        // the mouse has left brings it back.
        WM_NCHITTEST => {
            let at = OVERLAY.with_borrow(|overlay| {
                let (_, _, at) = overlay.badge.as_ref()?.drawn.as_ref()?;
                Some(*at)
            });
            if at.is_some_and(pointer_in) {
                hide_badge();
            }
            return HTTRANSPARENT as LRESULT;
        }
        WM_MOUSEACTIVATE => return MA_NOACTIVATE as LRESULT,
        WM_TIMER => {
            // SAFETY: the timer belongs to this window.
            unsafe { KillTimer(window, wparam) };
            forget_message();
            refresh();
        }
        // Its size follows the display the game is on.
        WM_DPICHANGED => {}
        // SAFETY: forwards the unchanged arguments Windows supplied.
        _ => return unsafe { DefWindowProcW(window, message, wparam, lparam) },
    }
    0
}

/// The panel's key was pressed. It opens only over the game, because the recorder goes on as if
/// the game were in front.
pub(crate) fn toggle_panel() {
    if !PANEL.get().is_null() {
        close_panel();
        refresh();
        return;
    }
    let view = OVERLAY.with_borrow(|overlay| overlay.view.clone());
    let Some(wanted) = &view.overlay else { return };
    let Some((spot, true)) = find_spot(wanted.game) else {
        return;
    };
    let Some(window) = make_panel(&view, spot) else {
        return;
    };
    hide_badge();
    panel_opens(window as isize, wanted.game);
    // SAFETY: the window belongs to this thread. Windows lets the program whose hotkey was pressed
    // come to the front.
    let in_front = unsafe {
        SetForegroundWindow(window);
        GetForegroundWindow() == window
    };
    if in_front {
        focus_first(window);
    } else {
        // It would be in the way and not hear its keys. Some games, often ones with a strict
        // anti-cheat, keep the focus; Naddle does not fight them for it, it says so.
        close_panel();
        say(PANEL_REFUSED);
    }
}

const PANEL_REFUSED: &str =
    "This game keeps the focus, so the panel cannot open. Your keys still work.";

/// Shows a message of the overlay itself, as `update` shows the recorder's.
fn say(text: &str) {
    let Some(badge) = badge_window() else {
        refresh();
        return;
    };
    OVERLAY.with_borrow_mut(|overlay| overlay.message = Some(text.into()));
    // SAFETY: the window belongs to this thread. A timer that already runs starts again.
    unsafe { SetTimer(badge, MESSAGE_TIMER, reading_time(text), None) };
    refresh();
}

fn focus_first(panel: HWND) {
    // SAFETY: both windows belong to this thread.
    unsafe { SetFocus(GetNextDlgTabItem(panel, std::ptr::null_mut(), 0)) };
}

/// The panel as it is drawn on this spot, with its distance from the edges of the display.
fn panel_layout(view: &TrayView, message: Option<&str>, spot: &Spot) -> (Layout, i32) {
    let inset = (PANEL_INSET * spot.scale).round() as i32;
    let room = spot.display.height - 2 * inset;
    (layout(view, message, spot.text_scale, room), inset)
}

/// Makes the panel with its controls and shows it, still without the focus.
fn make_panel(view: &TrayView, spot: Spot) -> Option<HWND> {
    let wanted = view.overlay.as_ref()?;
    let (layout, inset) = panel_layout(view, None, &spot);
    let window = top_window(PANEL_CLASS, Some(panel_procedure), WS_CLIPCHILDREN, 0)?;
    let sliders = INITCOMMONCONTROLSEX {
        dwSize: size_of::<INITCOMMONCONTROLSEX>() as u32,
        dwICC: ICC_BAR_CLASSES,
    };
    // SAFETY: the structure is fully initialised.
    unsafe { InitCommonControlsEx(&sliders) };
    let mut after_button = false;
    let mut controls = Vec::new();
    for (id, item) in (FIRST_CONTROL..).zip(&layout.items) {
        // Buttons next to each other are a group, in which the arrow keys move.
        let button = matches!(item.kind, Kind::Button { .. });
        let group = !(button && std::mem::replace(&mut after_button, button));
        after_button = button;
        controls.push(make_control(window, id, item, group));
    }
    let size = (layout.width, layout.height);
    OVERLAY.with_borrow_mut(|overlay| {
        overlay.panel = Some(Panel {
            window,
            game: wanted.game,
            spot,
            layout,
            controls,
        });
    });
    PANEL.set(window);
    let at = in_corner(wanted.settings.corner, spot.display, size, inset);
    show_at(window, at);
    Some(window)
}

/// Real Windows controls, so that the keyboard and Narrator work as everywhere else: the window
/// text is what Narrator reads. What they look like is drawn by `overlay_paint`.
fn make_control(panel: HWND, id: i32, item: &Item, group: bool) -> HWND {
    let (button, label) = (wide("BUTTON"), wide("STATIC"));
    let (class, style) = match &item.kind {
        Kind::Button { action, .. } => {
            let off = if action.is_none() { WS_DISABLED } else { 0 };
            (button.as_ptr(), BS_OWNERDRAW as u32 | WS_TABSTOP | off)
        }
        Kind::Slider(_) => (TRACKBAR_CLASSW, TBS_NOTICKS | TBS_FIXEDLENGTH | WS_TABSTOP),
        _ => (label.as_ptr(), SS_OWNERDRAW | SS_NOPREFIX),
    };
    let group = if group { WS_GROUP } else { 0 };
    let text = wide(&item.text);
    // SAFETY: the strings are NUL-terminated and outlive the call; the messages carry plain
    // values to the new control.
    unsafe {
        let control = CreateWindowExW(
            0,
            class,
            text.as_ptr(),
            WS_CHILD | WS_VISIBLE | style | group,
            item.area.x,
            item.area.y,
            item.area.width,
            item.area.height,
            panel,
            id as usize as _,
            GetModuleHandleW(std::ptr::null()),
            std::ptr::null(),
        );
        if let Kind::Slider(percent) = item.kind {
            SendMessageW(control, TBM_SETRANGEMAX, 0, LOUDEST);
            SendMessageW(control, TBM_SETLINESIZE, 0, VOLUME_STEP as LPARAM);
            SendMessageW(control, TBM_SETPAGESIZE, 0, 4 * VOLUME_STEP as LPARAM);
            SendMessageW(control, TBM_SETTHUMBLENGTH, item.area.height as WPARAM, 0);
            SendMessageW(control, TBM_SETPOS, 1, percent as LPARAM);
        }
        control
    }
}

/// Puts new texts and states into the open panel. False if it needs other controls, or belongs
/// somewhere else by now.
fn refresh_panel(view: &TrayView, message: Option<&str>, spot: Spot) -> bool {
    let game = view.overlay.as_ref().map(|wanted| wanted.game);
    let message = message.filter(|text| fits_panel(text, spot.text_scale));
    let (new, _) = panel_layout(view, message, &spot);
    let changes = OVERLAY.with_borrow_mut(|overlay| {
        let panel = overlay.panel.as_mut()?;
        let items = &mut panel.layout.items;
        let same_controls = items.len() == new.items.len()
            && items.iter().zip(&new.items).all(|(old, new)| {
                old.area == new.area
                    && std::mem::discriminant(&old.kind) == std::mem::discriminant(&new.kind)
            });
        if Some(panel.game) != game || panel.spot != spot || !same_controls {
            return None;
        }
        let mut changes = Vec::new();
        for ((old, new), &control) in items.iter_mut().zip(new.items).zip(&panel.controls) {
            // Volumes are changed here and nowhere else while the panel has the focus.
            if *old != new && !matches!(new.kind, Kind::Slider(_) | Kind::Percent) {
                changes.push((control, new.clone()));
                *old = new;
            }
        }
        Some(changes)
    });
    let Some(changes) = changes else { return false };
    for (control, item) in changes {
        let text = wide(&item.text);
        // SAFETY: the controls belong to this thread, and the text outlives the call.
        unsafe {
            if let Kind::Button { action, .. } = &item.kind {
                // The keyboard must not stay on a button that no longer works.
                if action.is_none() && GetFocus() == control {
                    SetFocus(GetNextDlgTabItem(PANEL.get(), control, 0));
                }
                EnableWindow(control, i32::from(action.is_some()));
            }
            SetWindowTextW(control, text.as_ptr());
            InvalidateRect(control, std::ptr::null(), 0);
        }
    }
    true
}

/// Closes the panel. The game comes to the front again, unless another window already has.
fn close_panel() {
    if PANEL.get().is_null() {
        return;
    }
    save_volumes();
    PANEL.set(std::ptr::null_mut());
    let Some(panel) = OVERLAY.with_borrow_mut(|overlay| overlay.panel.take()) else {
        return;
    };
    panel_closes();
    // SAFETY: the panel belongs to this thread; a game that has gone is refused.
    unsafe {
        if GetForegroundWindow() == panel.window {
            SetForegroundWindow(panel.game as HWND);
        }
        DestroyWindow(panel.window);
    }
}

/// Sends the Host each volume that is not the saved one.
fn save_volumes() {
    let controls = OVERLAY.with_borrow(|overlay| {
        let panel = overlay.panel.as_ref();
        panel.map_or_else(Vec::new, |panel| panel.controls.clone())
    });
    for (index, control) in controls.into_iter().enumerate() {
        let percent = position(control);
        let changed = OVERLAY.with_borrow_mut(|overlay| {
            let item = &mut overlay.panel.as_mut()?.layout.items[index];
            let saved = match &mut item.kind {
                Kind::Slider(saved) if *saved != percent => saved,
                _ => return None,
            };
            *saved = percent;
            Some(item.text.clone())
        });
        if let Some(channel) = changed {
            emit(ShellEvent::Volume { channel, percent });
        }
    }
}

fn position(slider: HWND) -> u16 {
    // SAFETY: asks a control of this thread. Other kinds of controls answer 0.
    unsafe { SendMessageW(slider, TBM_GETPOS, 0, 0) as u16 }
}

/// Gives the open panel its keys: Tab, the arrows, Enter and Esc. True if the message was one of
/// its own and is dealt with.
pub(crate) fn handles(message: &MSG) -> bool {
    let panel = PANEL.get();
    // SAFETY: the panel belongs to this thread, and the message came from its queue.
    !panel.is_null() && unsafe { IsDialogMessageW(panel, message) } != 0
}

/// Which item a control shows, the item, and the scale of the panel.
fn item_of(control: HWND) -> Option<(usize, Item, f32)> {
    OVERLAY.with_borrow(|overlay| {
        let panel = overlay.panel.as_ref()?;
        let index = panel.controls.iter().position(|&one| one == control)?;
        Some((index, panel.layout.items[index].clone(), panel.layout.scale))
    })
}

fn control_at(index: usize) -> Option<HWND> {
    OVERLAY.with_borrow(|overlay| overlay.panel.as_ref()?.controls.get(index).copied())
}

unsafe extern "system" fn panel_procedure(
    window: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    match message {
        WM_PAINT => {
            // SAFETY: paints this window between the two calls, as Windows asks for.
            unsafe {
                let mut paint: PAINTSTRUCT = std::mem::zeroed();
                let target = BeginPaint(window, &mut paint);
                OVERLAY.with_borrow(|overlay| {
                    if let Some(panel) = &overlay.panel {
                        let Layout {
                            width,
                            height,
                            scale,
                            ..
                        } = panel.layout;
                        background(width, height, scale).copy_to(target, 0, 0);
                    }
                });
                EndPaint(window, &paint);
            }
        }
        WM_ERASEBKGND => return 1,
        WM_DRAWITEM => {
            // SAFETY: the pointer is valid while this message is handled.
            let ask = unsafe { &*(lparam as *const DRAWITEMSTRUCT) };
            if let Some((index, mut item, scale)) = item_of(ask.hwndItem) {
                if item.kind == Kind::Percent
                    && let Some(slider) = index.checked_sub(1).and_then(control_at)
                {
                    item.text = format!("{}%", position(slider));
                }
                let look = Look {
                    focused: ask.itemState & ODS_FOCUS != 0,
                    pressed: ask.itemState & ODS_SELECTED != 0,
                };
                draw(&item, look, scale).copy_to(ask.hDC, 0, 0);
            }
            return 1;
        }
        WM_NOTIFY => {
            // SAFETY: only the sliders send this, and for drawing with this structure. Its header
            // comes first and is there for every notification.
            let ask = lparam as *const NMCUSTOMDRAW;
            let (code, slider) = unsafe { ((*ask).hdr.code, (*ask).hdr.hwndFrom) };
            if code == NM_CUSTOMDRAW
                && unsafe { (*ask).dwDrawStage } == CDDS_PREPAINT
                && let Some((_, mut item, scale)) = item_of(slider)
            {
                item.kind = Kind::Slider(position(slider));
                let look = Look {
                    // SAFETY: asks about this thread.
                    focused: unsafe { GetFocus() } == slider,
                    pressed: false,
                };
                draw(&item, look, scale).copy_to(unsafe { (*ask).hdc }, 0, 0);
                return CDRF_SKIPDEFAULT as LRESULT;
            }
            return CDRF_DODEFAULT as LRESULT;
        }
        WM_HSCROLL => {
            let slider = lparam as HWND;
            let percent = i32::from(position(slider));
            let step = (percent + VOLUME_STEP / 2) / VOLUME_STEP * VOLUME_STEP;
            let number = item_of(slider).and_then(|(index, ..)| control_at(index + 1));
            // SAFETY: the controls and the timer belong to this thread; the text outlives its
            // call.
            unsafe {
                if step != percent {
                    SendMessageW(slider, TBM_SETPOS, 1, step as LPARAM);
                }
                if let Some(number) = number {
                    SetWindowTextW(number, wide(&format!("{step}%")).as_ptr());
                    InvalidateRect(number, std::ptr::null(), 0);
                }
                SetTimer(window, VOLUME_TIMER, VOLUME_DELAY_MS, None);
            }
        }
        WM_TIMER => {
            // SAFETY: the timer belongs to this window.
            unsafe { KillTimer(window, wparam) };
            save_volumes();
        }
        // Enter presses the button that has the focus.
        DM_GETDEFID => {
            // SAFETY: asks about this thread.
            let id = unsafe { GetDlgCtrlID(GetFocus()) };
            return ((DC_HASDEFID << 16) | (id as u32 & 0xffff)) as LRESULT;
        }
        WM_COMMAND => {
            let (id, code) = ((wparam & 0xffff) as i32, (wparam >> 16) as u32);
            let pressed = usize::try_from(id - FIRST_CONTROL)
                .ok()
                .and_then(control_at)
                .and_then(item_of);
            if id == IDCANCEL {
                close_panel();
                refresh();
            } else if code == BN_CLICKED
                && let Some((_, item, _)) = pressed
                && let Kind::Button {
                    action: Some(action),
                    ..
                } = item.kind
            {
                act(action);
            }
        }
        // The panel closes a moment later: Windows is still changing the active window.
        WM_ACTIVATE if (wparam & 0xffff) as u32 == WA_INACTIVE => {
            // SAFETY: posts to this window, which may be gone by the time it arrives.
            unsafe { PostMessageW(window, LEAVE_MESSAGE, 0, 0) };
        }
        // Alt+F4 as well.
        LEAVE_MESSAGE | WM_CLOSE => {
            close_panel();
            refresh();
        }
        // The next view closes a panel whose display changed.
        WM_DPICHANGED => {}
        // SAFETY: forwards the unchanged arguments Windows supplied.
        _ => return unsafe { DefWindowProcW(window, message, wparam, lparam) },
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::overlay_paint::thumb;
    use crate::tray::{MenuLine, SINK, TrayAction};
    use naddle_core::HotkeyAction;
    use std::rc::Rc;
    use windows_sys::Win32::Foundation::{GENERIC_ALL, RECT};
    use windows_sys::Win32::System::StationsAndDesktops::{CreateDesktopW, SetThreadDesktop};
    use windows_sys::Win32::System::Threading::GetCurrentThreadId;
    use windows_sys::Win32::UI::Controls::TBM_GETTHUMBRECT;
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{
        GetActiveWindow, VK_DOWN, VK_ESCAPE, VK_RETURN, VK_RIGHT, VK_TAB, VK_UP,
    };
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        DispatchMessageW, GWL_EXSTYLE, GetWindowLongW, GetWindowRect, GetWindowTextW, IsWindow,
        PRF_CLIENT, SW_SHOWNA, WM_KEYDOWN, WM_PRINTCLIENT,
    };

    /// Runs on a desktop of its own, which is never shown: nothing appears on the user's screen
    /// and nothing there loses the focus.
    fn unseen(test: fn()) {
        let run = move || {
            let name = wide(&format!("NaddleTest{}", unsafe { GetCurrentThreadId() }));
            // SAFETY: the name outlives the call. The thread has no windows yet, so that it can
            // change its desktop, which goes when the thread and its windows have gone.
            unsafe {
                let desktop = CreateDesktopW(
                    name.as_ptr(),
                    std::ptr::null(),
                    std::ptr::null(),
                    0,
                    GENERIC_ALL,
                    std::ptr::null(),
                );
                assert!(!desktop.is_null() && SetThreadDesktop(desktop) != 0);
            }
            test();
            remove();
        };
        if let Err(panic) = std::thread::spawn(run).join() {
            std::panic::resume_unwind(panic);
        }
    }

    fn spot() -> Spot {
        Spot {
            display: Area {
                x: 0,
                y: 0,
                width: 1920,
                height: 1080,
            },
            scale: 1.5,
            text_scale: 1.5,
        }
    }

    fn view() -> TrayView {
        let line = |label: &str, action| MenuLine::Item {
            label: label.into(),
            action,
        };
        let save = TrayAction::Run(HotkeyAction::SaveReplay { seconds: 30 });
        TrayView {
            state: "Replay ready".into(),
            menu: vec![
                line("Replay ready: Game", None),
                MenuLine::Separator,
                line("Save last 30 seconds\tCtrl+Shift+F8", Some(save)),
                line("Pause", Some(TrayAction::Run(HotkeyAction::PauseResume))),
                line("Open clips folder", Some(TrayAction::OpenClips)),
                line("Open Naddle", Some(TrayAction::OpenStudio)),
                line("Quit", Some(TrayAction::Quit)),
            ],
            overlay: Some(OverlayView {
                game: 1,
                settings: OverlaySettings::default(),
                source: "Game".into(),
                recording_seconds: None,
                channels: vec![("Game".into(), 100), ("Voice chat".into(), 140)],
            }),
            ..TrayView::default()
        }
    }

    fn open() -> HWND {
        OVERLAY.with_borrow_mut(|overlay| overlay.view = view());
        let panel = make_panel(&view(), spot()).unwrap();
        focus_first(panel);
        panel
    }

    /// Presses a key in the panel, as the thread's message loop would.
    fn press(key: u16) {
        let message = MSG {
            hwnd: unsafe { GetFocus() },
            message: WM_KEYDOWN,
            wParam: key.into(),
            ..unsafe { std::mem::zeroed() }
        };
        if !handles(&message) {
            unsafe { DispatchMessageW(&message) };
        }
    }

    fn focused() -> String {
        text(unsafe { GetFocus() })
    }

    fn text(window: HWND) -> String {
        let mut text = [0; 100];
        let length = unsafe { GetWindowTextW(window, text.as_mut_ptr(), 100) };
        String::from_utf16_lossy(&text[..length as usize])
    }

    #[test]
    fn the_panel_works_with_the_keyboard_alone() {
        unseen(|| {
            let events = Rc::new(RefCell::new(Vec::new()));
            let sink = events.clone();
            SINK.set(Some(Box::new(move |event| sink.borrow_mut().push(event))));
            let panel = open();
            assert_eq!(unsafe { GetActiveWindow() }, panel);
            assert_eq!(focused(), "Save last 30 seconds");
            press(VK_RETURN);
            let save = TrayAction::Run(HotkeyAction::SaveReplay { seconds: 30 });
            assert_eq!(events.take(), [ShellEvent::Tray(save)]);
            press(VK_DOWN);
            assert_eq!(focused(), "Pause");
            press(VK_UP);
            assert_eq!(focused(), "Save last 30 seconds");
            press(VK_TAB);
            press(VK_TAB);
            // Narrator reads the channel's name at its slider.
            assert_eq!(focused(), "Game");
            press(VK_RIGHT);
            press(VK_RIGHT);
            let number = control_at(item_of(unsafe { GetFocus() }).unwrap().0 + 1);
            assert_eq!(text(number.unwrap()), "110%");
            assert!(events.borrow().is_empty());
            press(VK_ESCAPE);
            assert_eq!(unsafe { IsWindow(panel) }, 0);
            assert!(PANEL.get().is_null());
            // What was changed just before closing is not lost.
            let volume = ShellEvent::Volume {
                channel: "Game".into(),
                percent: 110,
            };
            assert_eq!(events.take(), [volume]);
        });
    }

    #[test]
    fn windows_shows_the_controls_as_they_are_drawn_and_finds_the_thumbs_there() {
        unseen(|| {
            open();
            let controls = OVERLAY.with_borrow(|overlay| {
                let panel = overlay.panel.as_ref().unwrap();
                panel.controls.clone()
            });
            for control in controls {
                let (_, item, scale) = item_of(control).unwrap();
                // SAFETY: the control belongs to this thread and draws into the canvas.
                let focused = unsafe { GetFocus() } == control;
                let mut shown = Canvas::new(item.area.width, item.area.height, [255, 0, 0]);
                let (print, dc) = (WM_PRINTCLIENT, shown.dc() as WPARAM);
                unsafe { SendMessageW(control, print, dc, PRF_CLIENT as LPARAM) };
                let look = Look {
                    focused,
                    pressed: false,
                };
                assert!(shown.same(&mut draw(&item, look, scale)), "{}", item.text);
                let Kind::Slider(percent) = item.kind else {
                    continue;
                };
                for position in [0, 100, 200, percent] {
                    let mut real = RECT::default();
                    // SAFETY: writes into the local.
                    unsafe {
                        SendMessageW(control, TBM_SETPOS, 1, position as LPARAM);
                        SendMessageW(control, TBM_GETTHUMBRECT, 0, &raw mut real as LPARAM);
                    }
                    let drawn = thumb(item.area, position, scale);
                    let x = real.left..=real.right;
                    let y = real.top..=real.bottom;
                    assert!(x.contains(&drawn.x) && x.contains(&(drawn.x + drawn.width)));
                    assert!(y.contains(&drawn.y) && y.contains(&(drawn.y + drawn.height)));
                }
            }
        });
    }

    #[test]
    fn the_badge_follows_its_game_and_never_takes_the_focus() {
        unseen(|| {
            let class = wide("STATIC");
            // SAFETY: the string outlives the call; the windows belong to this thread.
            let game = unsafe {
                let none = std::ptr::null_mut();
                let style = WS_POPUP | WS_VISIBLE;
                let name = class.as_ptr();
                CreateWindowExW(0, name, name, style, 0, 0, 640, 480, none, none, none, none)
            };
            let mut view = view();
            view.overlay.as_mut().unwrap().game = game as isize;
            let shown = || {
                let badge = OVERLAY.with_borrow(|overlay| Some(overlay.badge.as_ref()?.window));
                badge.filter(|badge| unsafe { IsWindowVisible(*badge) } != 0)
            };
            unsafe { SetFocus(game) };
            assert!(!update(&view, None));
            let badge = shown().unwrap();
            let style = unsafe { GetWindowLongW(badge, GWL_EXSTYLE) } as u32;
            assert_eq!(style, WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
            let size = || {
                let mut at = RECT::default();
                unsafe { GetWindowRect(badge, &mut at) };
                at.right - at.left
            };
            let dot = size();
            assert!(update(&view, Some("Marker added")));
            assert!(size() > 3 * dot);
            unsafe { SendMessageW(badge, WM_TIMER, MESSAGE_TIMER, 0) };
            assert_eq!(size(), dot);
            assert_eq!(unsafe { GetFocus() }, game);

            unsafe { ShowWindow(game, SW_HIDE) };
            // Said in another way then.
            assert!(!update(&view, Some("Marker added")));
            assert_eq!(shown(), None);
            unsafe { ShowWindow(game, SW_SHOWNA) };
            view.overlay.as_mut().unwrap().settings.dot = false;
            assert!(!update(&view, None));
            assert_eq!(shown(), None);
            assert!(update(&view, Some("Marker added")));
            // Switched off, there is no window at all.
            view.overlay = None;
            assert!(!update(&view, Some("Marker added")));
            assert_eq!(unsafe { IsWindow(badge) }, 0);
        });
    }
}
