//! The Host's tray icon and hotkeys, on a thread that does nothing but pump their messages.

use crate::hotkeys;
use naddle_core::Chord;
use std::cell::RefCell;
use std::io;
use std::sync::mpsc;
use std::thread::JoinHandle;
use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, POINT, WPARAM};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::UI::Shell::{
    NIF_ICON, NIF_INFO, NIF_MESSAGE, NIF_TIP, NIIF_INFO, NIM_ADD, NIM_DELETE, NIM_MODIFY,
    NOTIFYICONDATAW, Shell_NotifyIconW,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    AppendMenuW, CreatePopupMenu, CreateWindowExW, DefWindowProcW, DestroyMenu, DestroyWindow,
    DispatchMessageW, GetCursorPos, GetMessageW, IDI_APPLICATION, KillTimer, LoadIconW, MF_STRING,
    MSG, PostMessageW, PostQuitMessage, RegisterClassW, RegisterWindowMessageW, SendMessageW,
    SetForegroundWindow, SetTimer, TPM_NONOTIFY, TPM_RETURNCMD, TPM_RIGHTBUTTON, TrackPopupMenu,
    WM_APP, WM_CLOSE, WM_CONTEXTMENU, WM_DESTROY, WM_HOTKEY, WM_LBUTTONUP, WM_NULL, WM_RBUTTONUP,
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

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrayAction {
    SaveReplay,
    PauseResume,
    OpenStudio,
    Quit,
}

/// Menu order. A command ID is the position plus one, because zero means "dismissed".
const MENU: [(&str, TrayAction); 4] = [
    ("Save replay", TrayAction::SaveReplay),
    ("Pause / resume", TrayAction::PauseResume),
    ("Open Studio", TrayAction::OpenStudio),
    ("Quit recorder", TrayAction::Quit),
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ShellEvent {
    Tray(TrayAction),
    /// Index into the chords last given to [`Notifier::set_hotkeys`].
    Hotkey(usize),
}

type Sink = Box<dyn Fn(ShellEvent)>;

thread_local! {
    static SINK: RefCell<Option<Sink>> = const { RefCell::new(None) };
    static TIP: RefCell<String> = RefCell::new("Naddle".into());
    /// The message Explorer broadcasts when it has made a new taskbar.
    static TASKBAR_CREATED: std::cell::Cell<u32> = const { std::cell::Cell::new(0) };
    /// How many hotkeys are registered on the shell thread.
    static REGISTERED: std::cell::Cell<usize> = const { std::cell::Cell::new(0) };
}

struct HotkeyRequest {
    chords: Vec<Chord>,
    unavailable: Vec<usize>,
}

struct Notice {
    tip: String,
    balloon: Option<String>,
}

/// Updates the tray icon from any thread.
#[derive(Clone, Copy)]
pub struct Notifier {
    window: isize,
}

impl Notifier {
    /// Replaces the registered hotkeys. Returns the indexes another program already holds.
    pub fn set_hotkeys(&self, chords: &[Chord]) -> Vec<usize> {
        let mut request = HotkeyRequest {
            chords: chords.to_vec(),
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

    /// Sets the tooltip, and pops up `balloon` if given.
    pub fn show(&self, tip: &str, balloon: Option<&str>) {
        let notice = Box::into_raw(Box::new(Notice {
            tip: tip.into(),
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

fn emit(event: ShellEvent) {
    SINK.with_borrow(|sink| {
        if let Some(sink) = sink {
            sink(event);
        }
    });
}

fn wide(text: &str) -> Vec<u16> {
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
            let window = match create_window() {
                Ok(window) => window,
                Err(error) => {
                    let _ = ready.send(Err(error));
                    return;
                }
            };
            show_icon(window);
            let _ = ready.send(Ok(window as isize));
            // SAFETY: a standard message loop over a zero-initialised, writable MSG.
            unsafe {
                let mut message: MSG = std::mem::zeroed();
                while GetMessageW(&mut message, std::ptr::null_mut(), 0, 0) > 0 {
                    DispatchMessageW(&message);
                }
                let mut icon = icon_data(window);
                icon.uFlags = 0;
                Shell_NotifyIconW(NIM_DELETE, &icon);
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
            Ok(window)
        }
    }
}

fn icon_data(window: HWND) -> NOTIFYICONDATAW {
    // SAFETY: an all-zero NOTIFYICONDATAW is valid; LoadIconW with a system ID needs no module.
    let mut icon: NOTIFYICONDATAW = unsafe { std::mem::zeroed() };
    icon.cbSize = size_of::<NOTIFYICONDATAW>() as u32;
    icon.hWnd = window;
    icon.uID = ICON_ID;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = TRAY_MESSAGE;
    icon.hIcon = unsafe { LoadIconW(std::ptr::null_mut(), IDI_APPLICATION) };
    TIP.with_borrow(|tip| copy_into(&mut icon.szTip, tip));
    icon
}

/// Puts the icon in the taskbar, and tries again later if that did not work: at sign-in Explorer
/// can be too busy to answer, and the recorder would run without any sign of it. Hotkeys work
/// meanwhile.
fn show_icon(window: HWND) {
    let icon = icon_data(window);
    // SAFETY: `icon` is fully initialised; the window and the timer belong to this thread.
    unsafe {
        // Changing it comes first: an add that Explorer answered too late has still worked, and
        // adding it again would fail for good.
        if Shell_NotifyIconW(NIM_MODIFY, &icon) != 0 || Shell_NotifyIconW(NIM_ADD, &icon) != 0 {
            KillTimer(window, ICON_TIMER);
        } else {
            SetTimer(window, ICON_TIMER, ICON_RETRY_MS, None);
        }
    }
}

fn show_menu(window: HWND) {
    // SAFETY: the menu is created, used and destroyed here; every label outlives its call.
    let chosen = unsafe {
        let menu = CreatePopupMenu();
        if menu.is_null() {
            return;
        }
        for (position, (label, _)) in MENU.iter().enumerate() {
            AppendMenuW(menu, MF_STRING, position + 1, wide(label).as_ptr());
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
    if let Some((_, action)) = usize::try_from(chosen - 1).ok().and_then(|i| MENU.get(i)) {
        emit(ShellEvent::Tray(*action));
    }
}

unsafe extern "system" fn window_procedure(
    window: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    if message != 0 && message == TASKBAR_CREATED.get() {
        show_icon(window);
        return 0;
    }
    match message {
        NOTICE_MESSAGE => {
            // SAFETY: the pointer is the box sent by `Notifier::show`, received once.
            let notice = unsafe { Box::from_raw(lparam as *mut Notice) };
            TIP.set(notice.tip);
            let mut icon = icon_data(window);
            if let Some(balloon) = &notice.balloon {
                icon.uFlags |= NIF_INFO;
                icon.dwInfoFlags = NIIF_INFO;
                copy_into(&mut icon.szInfoTitle, "Naddle");
                copy_into(&mut icon.szInfo, balloon);
            }
            // SAFETY: modifying this thread's own icon.
            if unsafe { Shell_NotifyIconW(NIM_MODIFY, &icon) } == 0 {
                show_icon(window);
            }
        }
        WM_TIMER => show_icon(window),
        WM_HOTKEY => emit(ShellEvent::Hotkey(wparam)),
        HOTKEYS_MESSAGE => {
            // SAFETY: the pointer is the request that `Notifier::set_hotkeys` is blocked on.
            let request = unsafe { &mut *(lparam as *mut HotkeyRequest) };
            let previous = REGISTERED.get();
            request.unavailable = hotkeys::replace(window, previous, &request.chords);
            REGISTERED.set(request.chords.len());
        }
        TRAY_MESSAGE => {
            if matches!(lparam as u32, WM_LBUTTONUP | WM_RBUTTONUP | WM_CONTEXTMENU) {
                show_menu(window);
            }
        }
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
