//! The Host's tray icon, hotkeys and overlay, on a thread that does nothing but pump their messages.

use crate::hotkeys;
use crate::overlay::{self, OverlayView};
use crate::tray_icon::TrayIcon;
use naddle_core::{Chord, HotkeyAction};
use std::cell::RefCell;
use std::io;
use std::sync::mpsc;
use std::thread::JoinHandle;
use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, POINT, WPARAM};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, GetDpiForWindow, GetSystemMetricsForDpi,
    SetThreadDpiAwarenessContext,
};
use windows_sys::Win32::UI::Shell::{
    NIF_ICON, NIF_INFO, NIF_MESSAGE, NIF_TIP, NIIF_INFO, NIM_ADD, NIM_DELETE, NIM_MODIFY,
    NIN_BALLOONUSERCLICK, NOTIFYICONDATAW, QUNS_RUNNING_D3D_FULL_SCREEN,
    SHQueryUserNotificationState, Shell_NotifyIconW,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    AppendMenuW, CreateIcon, CreatePopupMenu, CreateWindowExW, DefWindowProcW, DestroyIcon,
    DestroyMenu, DestroyWindow, DispatchMessageW, GetCursorPos, GetMessageW, HICON, KillTimer,
    MF_GRAYED, MF_SEPARATOR, MF_STRING, MSG, PostMessageW, PostQuitMessage, RegisterClassW,
    RegisterWindowMessageW, SM_CXSMICON, SendMessageW, SetForegroundWindow, SetMenuDefaultItem,
    SetTimer, TPM_NONOTIFY, TPM_RETURNCMD, TPM_RIGHTBUTTON, TrackPopupMenu, WM_APP, WM_CLOSE,
    WM_CONTEXTMENU, WM_DESTROY, WM_DPICHANGED, WM_HOTKEY, WM_LBUTTONUP, WM_NULL, WM_RBUTTONUP,
    WM_TIMER, WNDCLASSW,
};

const TRAY_MESSAGE: u32 = WM_APP + 1;
const ICON_ID: u32 = 1;
/// Runs while the icon still has to get into the taskbar.
const ICON_TIMER: usize = 1;
const ICON_RETRY_MS: u32 = 5_000;
/// Carries a boxed [`Notice`] to the shell thread.
const NOTICE_MESSAGE: u32 = WM_APP + 2;
/// Carries a [`HotkeyRequest`]; sent, so the answer is ready when the call returns.
const HOTKEYS_MESSAGE: u32 = WM_APP + 3;
const CLASS: &str = "NaddleV3HostWindow";

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum TrayAction {
    Run(HotkeyAction),
    OpenClips,
    OpenStudio,
    /// A click on a message such as "Clip saved": Naddle opens on that clip.
    OpenSavedClip,
    Quit,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum MenuLine {
    Separator,
    Item {
        /// Text after a tab is aligned to the right.
        label: String,
        /// `None` greys the line out.
        action: Option<TrayAction>,
    },
}

/// What the tray shows. [`TrayAction::OpenStudio`] is also what a click on the icon does, so its
/// menu line is bold.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TrayView {
    pub icon: TrayIcon,
    /// What the recorder is doing, with the time of a running recording.
    pub state: String,
    pub tip: String,
    pub menu: Vec<MenuLine>,
    /// `None` when there is no overlay to show.
    pub overlay: Option<OverlayView>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ShellEvent {
    Tray(TrayAction),
    /// Index into the chords last given to [`Notifier::set_hotkeys`].
    Hotkey(usize),
    /// A volume was changed in the overlay's panel.
    Volume {
        channel: String,
        percent: u16,
    },
}

type Sink = Box<dyn Fn(ShellEvent)>;

thread_local! {
    pub(crate) static SINK: RefCell<Option<Sink>> = const { RefCell::new(None) };
    static VIEW: RefCell<TrayView> = RefCell::new(TrayView {
        tip: "Naddle".into(),
        ..TrayView::default()
    });
    /// The message Explorer broadcasts when it has made a new taskbar.
    static TASKBAR_CREATED: std::cell::Cell<u32> = const { std::cell::Cell::new(0) };
    /// How many hotkeys are registered on the shell thread.
    static REGISTERED: std::cell::Cell<usize> = const { std::cell::Cell::new(0) };
    /// The one of them that opens the overlay's panel.
    static PANEL_KEY: std::cell::Cell<Option<usize>> = const { std::cell::Cell::new(None) };
    static WINDOW: std::cell::Cell<HWND> = const { std::cell::Cell::new(std::ptr::null_mut()) };
}

struct HotkeyRequest {
    chords: Vec<Chord>,
    panel: Option<usize>,
    unavailable: Vec<usize>,
}

struct Notice {
    view: TrayView,
    balloon: Option<String>,
}

/// Updates the tray icon from any thread.
#[derive(Clone, Copy)]
pub struct Notifier {
    window: isize,
}

impl Notifier {
    /// Replaces the registered hotkeys. The one with the index `panel` opens the overlay's panel
    /// and causes no event: only here, on the thread that gets the key press, may the panel come
    /// to the front. Returns the indexes another program already holds.
    pub fn set_hotkeys(&self, chords: &[Chord], panel: Option<usize>) -> Vec<usize> {
        let mut request = HotkeyRequest {
            chords: chords.to_vec(),
            panel,
            unavailable: Vec::new(),
        };
        // SAFETY: SendMessageW returns only after the window procedure has finished with
        // `request`, which lives on this stack frame until then.
        unsafe {
            SendMessageW(
                self.window as HWND,
                HOTKEYS_MESSAGE,
                0,
                (&raw mut request) as LPARAM,
            )
        };
        request.unavailable
    }

    /// Sets the icon, tooltip, menu and overlay. `balloon` is shown by the overlay, or pops up if
    /// the overlay cannot be seen.
    pub fn show(&self, view: TrayView, balloon: Option<&str>) {
        let notice = Box::into_raw(Box::new(Notice {
            view,
            balloon: balloon.map(Into::into),
        }));
        // SAFETY: ownership of the box passes to the window procedure; it is taken back here if
        // the message could not be queued.
        unsafe {
            if PostMessageW(self.window as HWND, NOTICE_MESSAGE, 0, notice as LPARAM) == 0 {
                drop(Box::from_raw(notice));
            }
        }
    }
}

fn copy_into(target: &mut [u16], text: &str) {
    let last = target.len() - 1;
    for (slot, unit) in target
        .iter_mut()
        .zip(text.encode_utf16().take(last).chain(Some(0)))
    {
        *slot = unit;
    }
}

pub(crate) fn emit(event: ShellEvent) {
    SINK.with_borrow(|sink| {
        if let Some(sink) = sink {
            sink(event);
        }
    });
}

pub(crate) fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(Some(0)).collect()
}

/// The tray icon and hotkeys live until this is dropped.
pub struct Shell {
    window: isize,
    thread: Option<JoinHandle<()>>,
}

impl Shell {
    /// `on_event` runs on the shell thread and must return quickly. No hotkeys are registered
    /// until [`Notifier::set_hotkeys`] is called.
    pub fn start(on_event: impl Fn(ShellEvent) + Send + 'static) -> io::Result<Self> {
        let (ready, started) = mpsc::channel();
        let thread = std::thread::spawn(move || {
            SINK.set(Some(Box::new(on_event)));
            // SAFETY: changes this thread only. Without it Windows would stretch the icon and the
            // menu on a scaled display.
            unsafe { SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) };
            let window = match create_window() {
                Ok(window) => window,
                Err(error) => {
                    let _ = ready.send(Err(error));
                    return;
                }
            };
            show_icon(window, None);
            let _ = ready.send(Ok(window as isize));
            // SAFETY: a standard message loop over a zero-initialised, writable MSG.
            unsafe {
                let mut message: MSG = std::mem::zeroed();
                while GetMessageW(&mut message, std::ptr::null_mut(), 0, 0) > 0 {
                    if !overlay::handles(&message) {
                        DispatchMessageW(&message);
                    }
                }
                Shell_NotifyIconW(NIM_DELETE, &icon_data(window));
            }
        });
        let window = started
            .recv()
            .map_err(|_| io::Error::other("the tray thread ended during startup"))??;
        Ok(Self {
            window,
            thread: Some(thread),
        })
    }

    pub fn notifier(&self) -> Notifier {
        Notifier {
            window: self.window,
        }
    }
}

impl Drop for Shell {
    fn drop(&mut self) {
        // SAFETY: posting to a window handle is safe even if the window is already gone.
        let posted = unsafe { PostMessageW(self.window as HWND, WM_CLOSE, 0, 0) } != 0;
        if let (true, Some(thread)) = (posted, self.thread.take()) {
            let _ = thread.join();
        }
    }
}

fn create_window() -> io::Result<HWND> {
    let class = wide(CLASS);
    let title = wide("Naddle V3 Host");
    // SAFETY: the strings are NUL-terminated and outlive both calls, and the window procedure has
    // the required signature. Registering the class twice fails harmlessly.
    unsafe {
        let instance = GetModuleHandleW(std::ptr::null());
        let mut definition: WNDCLASSW = std::mem::zeroed();
        definition.lpfnWndProc = Some(window_procedure);
        definition.hInstance = instance;
        definition.lpszClassName = class.as_ptr();
        RegisterClassW(&definition);
        TASKBAR_CREATED.set(RegisterWindowMessageW(wide("TaskbarCreated").as_ptr()));
        let window = CreateWindowExW(
            0,
            class.as_ptr(),
            title.as_ptr(),
            0,
            0,
            0,
            0,
            0,
            // A hidden top-level window: message-only windows do not hear broadcasts.
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            instance,
            std::ptr::null(),
        );
        if window.is_null() {
            Err(io::Error::last_os_error())
        } else {
            WINDOW.set(window);
            Ok(window)
        }
    }
}

/// Names the icon, and nothing more.
fn icon_data(window: HWND) -> NOTIFYICONDATAW {
    // SAFETY: an all-zero NOTIFYICONDATAW is valid.
    let mut icon: NOTIFYICONDATAW = unsafe { std::mem::zeroed() };
    icon.cbSize = size_of::<NOTIFYICONDATAW>() as u32;
    icon.hWnd = window;
    icon.uID = ICON_ID;
    icon
}

/// Draws `icon` for the scale of the main display, where the hidden window is. The caller destroys
/// it.
fn draw(window: HWND, icon: TrayIcon) -> HICON {
    // SAFETY: both calls take plain values; `window` belongs to this thread.
    let size = unsafe { GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(window)) }.max(16);
    let pixels = icon.pixels(size as usize);
    // One bit per pixel in rows of whole words. All zero: the opacity in `pixels` decides.
    let mask = vec![0u8; (size as usize).div_ceil(16) * 2 * size as usize];
    // SAFETY: both buffers have the length that the size and the 32 bits per pixel call for, and
    // Windows copies them.
    unsafe {
        CreateIcon(
            std::ptr::null_mut(),
            size,
            size,
            1,
            32,
            mask.as_ptr(),
            pixels.as_ptr(),
        )
    }
}

/// Puts the icon in the taskbar, and tries again later if that did not work: at sign-in Explorer
/// can be too busy to answer, and the recorder would run without any sign of it. Hotkeys work
/// meanwhile.
fn show_icon(window: HWND, balloon: Option<&str>) {
    let mut icon = icon_data(window);
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = TRAY_MESSAGE;
    VIEW.with_borrow(|view| {
        copy_into(&mut icon.szTip, &view.tip);
        icon.hIcon = draw(window, view.icon);
    });
    if let Some(balloon) = balloon {
        icon.uFlags |= NIF_INFO;
        icon.dwInfoFlags = NIIF_INFO;
        copy_into(&mut icon.szInfoTitle, "Naddle");
        copy_into(&mut icon.szInfo, balloon);
    }
    // SAFETY: `icon` is fully initialised; the window and the timer belong to this thread. The
    // taskbar keeps its own copy of the drawn icon.
    unsafe {
        // Changing it comes first: an add that Explorer answered too late has still worked, and
        // adding it again would fail for good.
        if Shell_NotifyIconW(NIM_MODIFY, &icon) != 0 || Shell_NotifyIconW(NIM_ADD, &icon) != 0 {
            KillTimer(window, ICON_TIMER);
        } else {
            SetTimer(window, ICON_TIMER, ICON_RETRY_MS, None);
        }
        DestroyIcon(icon.hIcon);
    }
}

/// Passes on what was chosen in the menu, on the icon or in the overlay's panel.
pub(crate) fn act(action: TrayAction) {
    if matches!(action, TrayAction::OpenStudio | TrayAction::OpenSavedClip) {
        // SAFETY: takes a handle of this thread. Windows lets only a program started by the one in
        // front come to the front itself, so this one goes there first.
        unsafe { SetForegroundWindow(WINDOW.get()) };
    }
    emit(ShellEvent::Tray(action));
}

/// Whether a game has the display to itself, so that no other window may be seen on it.
fn exclusive_full_screen() -> bool {
    let mut state = 0;
    // SAFETY: writes into the local.
    let asked = unsafe { SHQueryUserNotificationState(&mut state) };
    asked >= 0 && state == QUNS_RUNNING_D3D_FULL_SCREEN
}

fn show_menu(window: HWND) {
    // A copy: the view can change while the menu is open.
    let lines = VIEW.with_borrow(|view| view.menu.clone());
    // SAFETY: the menu is created, used and destroyed here; every label outlives its call.
    let chosen = unsafe {
        let menu = CreatePopupMenu();
        if menu.is_null() {
            return;
        }
        // A command ID is the position plus one, because zero means "dismissed".
        for (id, line) in (1..).zip(&lines) {
            match line {
                MenuLine::Separator => {
                    AppendMenuW(menu, MF_SEPARATOR, 0, std::ptr::null());
                }
                MenuLine::Item { label, action } => {
                    let grey = if action.is_none() { MF_GRAYED } else { 0 };
                    // A single "&" would underline the next letter.
                    let label = wide(&label.replace('&', "&&"));
                    AppendMenuW(menu, MF_STRING | grey, id, label.as_ptr());
                    if *action == Some(TrayAction::OpenStudio) {
                        SetMenuDefaultItem(menu, id as u32, 0);
                    }
                }
            }
        }
        let mut cursor = POINT { x: 0, y: 0 };
        GetCursorPos(&mut cursor);
        // Without these two calls the menu does not close when the user clicks elsewhere.
        SetForegroundWindow(window);
        let chosen = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            cursor.x,
            cursor.y,
            0,
            window,
            std::ptr::null(),
        );
        DestroyMenu(menu);
        PostMessageW(window, WM_NULL, 0, 0);
        chosen
    };
    let line = usize::try_from(chosen - 1).ok().and_then(|i| lines.get(i));
    if let Some(MenuLine::Item {
        action: Some(action),
        ..
    }) = line
    {
        act(action.clone());
    }
}

unsafe extern "system" fn window_procedure(
    window: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    if message != 0 && message == TASKBAR_CREATED.get() {
        show_icon(window, None);
        return 0;
    }
    match message {
        NOTICE_MESSAGE => {
            // SAFETY: the pointer is the box sent by `Notifier::show`, received once.
            let mut notice = unsafe { Box::from_raw(lparam as *mut Notice) };
            let seen = overlay::update(&notice.view, notice.balloon.as_deref());
            if seen && !exclusive_full_screen() {
                notice.balloon = None;
            }
            let before = VIEW.replace(notice.view);
            // While a session is recorded only the menu changes, every second.
            let same = VIEW.with_borrow(|now| now.icon == before.icon && now.tip == before.tip);
            if !same || notice.balloon.is_some() {
                show_icon(window, notice.balloon.as_deref());
            }
        }
        WM_TIMER | WM_DPICHANGED => show_icon(window, None),
        WM_HOTKEY if PANEL_KEY.get() == Some(wparam) => overlay::toggle_panel(),
        WM_HOTKEY => emit(ShellEvent::Hotkey(wparam)),
        HOTKEYS_MESSAGE => {
            // SAFETY: the pointer is the request that `Notifier::set_hotkeys` is blocked on.
            let request = unsafe { &mut *(lparam as *mut HotkeyRequest) };
            let previous = REGISTERED.get();
            request.unavailable = hotkeys::replace(window, previous, &request.chords);
            REGISTERED.set(request.chords.len());
            PANEL_KEY.set(request.panel);
        }
        TRAY_MESSAGE => match lparam as u32 {
            WM_LBUTTONUP => act(TrayAction::OpenStudio),
            NIN_BALLOONUSERCLICK => act(TrayAction::OpenSavedClip),
            WM_RBUTTONUP | WM_CONTEXTMENU => show_menu(window),
            _ => {}
        },
        // SAFETY: called by Windows on the thread that owns `window`.
        WM_CLOSE => unsafe {
            DestroyWindow(window);
        },
        // SAFETY: ends this thread's message loop.
        WM_DESTROY => unsafe { PostQuitMessage(0) },
        // SAFETY: forwards the unchanged arguments Windows supplied.
        _ => return unsafe { DefWindowProcW(window, message, wparam, lparam) },
    }
    0
}
