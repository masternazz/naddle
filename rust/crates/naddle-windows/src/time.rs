use windows::Win32::System::SystemInformation::GetLocalTime;

/// The local date and time in a form that is valid in a file name and sorts by age.
pub fn local_timestamp() -> String {
    // SAFETY: takes no arguments and returns the structure by value.
    let t = unsafe { GetLocalTime() };
    format!(
        "{:04}-{:02}-{:02} {:02}-{:02}-{:02}",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond
    )
}
