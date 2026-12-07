//! One program's sound, with the programs it started (Windows "process loopback"). Nothing
//! else the PC plays is included.

use crate::CapabilityError;
use crate::audio::{Open, Packet, Stamper, drain, drain_with, format, notice_key};
use crate::wait::Wake;
use naddle_core::{ChannelId, ProcessEntry, stamp_is_sane, voice_root};
use std::mem::ManuallyDrop;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Sender};
use std::time::{Duration, Instant};
use windows::Wdk::System::SystemServices::RtlGetVersion;
use windows::Win32::Foundation::{CloseHandle, E_UNEXPECTED};
use windows::Win32::Media::Audio::*;
use windows::Win32::System::Com::StructuredStorage::{
    PROPVARIANT, PROPVARIANT_0_0, PROPVARIANT_0_0_0,
};
use windows::Win32::System::Com::{BLOB, IAgileObject, IAgileObject_Impl};
use windows::Win32::System::Diagnostics::ToolHelp::{
    CreateToolhelp32Snapshot, PROCESSENTRY32W, Process32FirstW, Process32NextW, TH32CS_SNAPPROCESS,
};
use windows::Win32::System::RemoteDesktop::ProcessIdToSessionId;
use windows::Win32::System::SystemInformation::OSVERSIONINFOW;
use windows::Win32::System::Variant::VT_BLOB;
use windows::core::{Interface, Ref, implement};

/// The first Windows build with process loopback.
const MINIMUM_BUILD: u32 = 20_348;
/// How long the sound system gets to answer an activation.
const ACTIVATION_WAIT: Duration = Duration::from_secs(3);
/// How often the wanted program is looked for again.
const RECHECK: Duration = Duration::from_secs(2);

pub(crate) enum Target {
    /// This process and the programs it started.
    Fixed(u32),
    /// The first running program of the list; found again when it restarts.
    Program(Vec<String>),
}

pub fn supported() -> bool {
    let mut version = OSVERSIONINFOW {
        dwOSVersionInfoSize: std::mem::size_of::<OSVERSIONINFOW>() as u32,
        ..Default::default()
    };
    // SAFETY: the structure is initialised with its own size, as the call requires.
    let status = unsafe { RtlGetVersion(&mut version) };
    status.is_ok() && version.dwMajorVersion >= 10 && version.dwBuildNumber >= MINIMUM_BUILD
}

/// Whether the process belongs to this sign-in. Copies that Windows or another user runs play
/// nothing here. A process that cannot be asked counts as ours.
fn in_this_session(pid: u32) -> bool {
    let session = |pid: u32| {
        let mut id = 0;
        // SAFETY: writes one number to a valid local.
        unsafe { ProcessIdToSessionId(pid, &mut id) }
            .ok()
            .map(|()| id)
    };
    session(pid).is_none_or(|theirs| Some(theirs) == session(std::process::id()))
}

/// Every process of these programs in this sign-in, as the system lists them now.
pub(crate) fn processes(programs: &[String]) -> Vec<ProcessEntry> {
    let mut found = Vec::new();
    // SAFETY: the snapshot handle is closed after use, and the entry is sized as required.
    unsafe {
        let Ok(snapshot) = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) else {
            return found;
        };
        let mut entry = PROCESSENTRY32W {
            dwSize: std::mem::size_of::<PROCESSENTRY32W>() as u32,
            ..Default::default()
        };
        let mut more = Process32FirstW(snapshot, &mut entry).is_ok();
        while more {
            let length = entry.szExeFile.iter().position(|&c| c == 0).unwrap_or(0);
            let executable = String::from_utf16_lossy(&entry.szExeFile[..length]);
            let named = |program: &String| {
                let name = program.rsplit(['\\', '/']).next().unwrap_or(program);
                name.eq_ignore_ascii_case(&executable)
            };
            if programs.iter().any(named) && in_this_session(entry.th32ProcessID) {
                found.push(ProcessEntry {
                    id: entry.th32ProcessID,
                    parent: entry.th32ParentProcessID,
                    executable,
                });
            }
            more = Process32NextW(snapshot, &mut entry).is_ok();
        }
        let _ = CloseHandle(snapshot);
    }
    found
}

/// Called by Windows on one of its own threads, so it must be agile.
#[implement(IActivateAudioInterfaceCompletionHandler, IAgileObject)]
struct Completion(Mutex<Sender<Activated>>);

/// The activation result, handed from Windows' thread to the one waiting in `open_process`.
struct Activated(windows::core::Result<IAudioClient>);

// SAFETY: WASAPI audio clients are free-threaded, and the client is only used by the waiting
// thread once it has been received. `#[implement]` needs `Send + Sync` since windows 0.101.
unsafe impl Send for Activated {}

impl IAgileObject_Impl for Completion_Impl {}

impl IActivateAudioInterfaceCompletionHandler_Impl for Completion_Impl {
    fn ActivateCompleted(
        &self,
        operation: Ref<'_, IActivateAudioInterfaceAsyncOperation>,
    ) -> windows::core::Result<()> {
        let result = (|| {
            let operation = operation.ok()?;
            let mut status = windows::core::HRESULT(0);
            let mut interface = None;
            // SAFETY: both outputs are locals.
            unsafe { operation.GetActivateResult(&mut status, &mut interface)? };
            status.ok()?;
            interface.ok_or(E_UNEXPECTED)?.cast::<IAudioClient>()
        })();
        let _ = self
            .0
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .send(Activated(result));
        Ok(())
    }
}

/// Opens process loopback for `pid` as 48 kHz 16-bit stereo.
pub(crate) fn open_process(pid: u32) -> Result<Open, CapabilityError> {
    crate::com::initialise()?;
    let mut parameters = AUDIOCLIENT_ACTIVATION_PARAMS {
        ActivationType: AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK,
        Anonymous: AUDIOCLIENT_ACTIVATION_PARAMS_0 {
            ProcessLoopbackParams: AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS {
                TargetProcessId: pid,
                ProcessLoopbackMode: PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE,
            },
        },
    };
    // Never dropped: it would free `pBlobData`, which points at `parameters`, not at heap memory.
    let mut blob = ManuallyDrop::new(PROPVARIANT::default());
    blob.Anonymous.Anonymous = ManuallyDrop::new(PROPVARIANT_0_0 {
        vt: VT_BLOB,
        wReserved1: 0,
        wReserved2: 0,
        wReserved3: 0,
        Anonymous: PROPVARIANT_0_0_0 {
            blob: BLOB {
                cbSize: std::mem::size_of::<AUDIOCLIENT_ACTIVATION_PARAMS>() as u32,
                pBlobData: (&raw mut parameters).cast(),
            },
        },
    });
    let (answer, answered) = mpsc::channel();
    let handler: IActivateAudioInterfaceCompletionHandler = Completion(Mutex::new(answer)).into();
    // SAFETY: `parameters` and `blob` live until the activation answers or times out; Windows
    // copies the blob during the call.
    let _operation = unsafe {
        ActivateAudioInterfaceAsync(
            VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
            &IAudioClient::IID,
            Some(&*blob),
            &handler,
        )?
    };
    let client = answered
        .recv_timeout(ACTIVATION_WAIT)
        .map_err(|_| CapabilityError("Windows did not answer in time".into()))?
        .0?;
    let format = format();
    let event = Wake::new()?;
    // SAFETY: the process-loopback client takes an explicit format (it has no mix format) and
    // the event flag; `format` and the event outlive the calls.
    unsafe {
        client.Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK
                | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
            // One second, as for a device.
            10_000_000,
            0,
            &format,
            None,
        )?;
        client.SetEventHandle(event.handle())?;
        let capture: IAudioCaptureClient = client.GetService()?;
        client.Start()?;
        Ok(Open {
            client,
            capture,
            device: String::new(),
            event,
            events: true,
        })
    }
}

/// Records the target until `stopping`. A program that is not running leaves the channel silent;
/// one that starts, ends or restarts is attached again within a couple of seconds.
pub(crate) fn run(
    channel: ChannelId,
    name: &str,
    target: Target,
    sink: &mut crate::voice_stage::Sink,
    notices: &crate::audio::Notices,
    stopping: &AtomicBool,
) {
    let key = notice_key(name);
    let mut attached: Option<(u32, Open)> = None;
    let mut stamper = Stamper::default();
    let mut lost = false;
    let mut checked: Option<Instant> = None;
    while !stopping.load(Ordering::Relaxed) {
        if checked.is_none_or(|at| at.elapsed() >= RECHECK) {
            checked = Some(Instant::now());
            let wanted = match &target {
                Target::Fixed(pid) => Some(*pid),
                Target::Program(list) => voice_root(&processes(list), list),
            };
            if wanted != attached.as_ref().map(|(pid, _)| *pid) || lost {
                if let Some((_, old)) = attached.take() {
                    old.stop();
                }
                lost = false;
                match wanted.map(open_process) {
                    Some(Ok(open)) => {
                        attached = wanted.map(|pid| (pid, open));
                        notices.clear(&key);
                    }
                    Some(Err(error)) => notices.set(
                        &key,
                        format!("{name}: could not record that program's sound ({error})."),
                    ),
                    None => notices.clear(&key),
                }
            }
        }
        match &attached {
            Some((_, open)) => {
                open.event.wait(Duration::from_millis(30));
                lost = drain(&open.capture, channel, sink, &mut stamper).is_err();
            }
            None => std::thread::sleep(Duration::from_millis(50)),
        }
    }
    if let Some((_, open)) = attached {
        open.stop();
    }
}

/// What `naddle-doctor audio --process` found. Samples are read for their level and discarded.
#[derive(Debug, Default)]
pub struct ProbeReport {
    pub process: u32,
    pub packets: u32,
    pub frames: u64,
    pub silent_packets: u32,
    /// Packets whose device timestamp was plausible.
    pub sane_timestamps: u32,
    /// Whether any sample rose above about -60 dBFS.
    pub audible: bool,
}

/// Records the first running copy of `executable` for `duration`, keeping only counts.
pub fn probe(executable: &str, duration: Duration) -> Result<ProbeReport, CapabilityError> {
    let program = [executable.to_string()];
    let pid = voice_root(&processes(&program), &program)
        .ok_or_else(|| CapabilityError(format!("{executable} is not running")))?;
    let open = open_process(pid)?;
    let mut report = ProbeReport {
        process: pid,
        ..Default::default()
    };
    let end = Instant::now() + duration;
    while Instant::now() < end {
        open.event.wait(Duration::from_millis(30));
        let result = drain_with(&open.capture, |packet: Packet| {
            report.packets += 1;
            report.frames += u64::from(packet.frames);
            report.silent_packets += u32::from(packet.silent);
            let arrival = crate::recorder::now();
            report.sane_timestamps +=
                u32::from(!packet.timestamp_error && stamp_is_sane(packet.position, arrival));
            report.audible |= packet
                .data
                .chunks_exact(2)
                .any(|pair| i16::from_le_bytes([pair[0], pair[1]]).unsigned_abs() > 32);
        });
        if let Err(error) = result {
            open.stop();
            return Err(error.into());
        }
    }
    open.stop();
    Ok(report)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_named_programs_are_listed() {
        let me = std::env::current_exe().unwrap();
        let found = processes(&[me.to_string_lossy().into_owned()]);
        assert!(found.iter().any(|p| p.id == std::process::id()));
        assert!(processes(&[]).is_empty());
    }
}
