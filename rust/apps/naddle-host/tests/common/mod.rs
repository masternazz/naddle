#![allow(dead_code)]
use naddle_core::{CaptureMode, FocusPrivacy, RecorderSettings, StoreError, V3Config};
use naddle_host::{
    CapturePort, CaptureStart, ClipWriter, HostLifecycle, RecoveryJournal, SessionWait,
    SettingsSource,
};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

#[derive(Default)]
pub struct Capture {
    pub calls: Vec<String>,
    pub alive: bool,
    pub fail_start: bool,
    pub fail_save: bool,
    pub masked: bool,
    pub failure: Option<String>,
    pub save_delay: std::time::Duration,
    /// The session file being written, while one runs.
    pub session: Option<PathBuf>,
    /// The session ended by itself (the game closed, the disk failed).
    pub session_over: bool,
    pub session_error: Option<String>,
}

pub struct FakeCapture(pub Arc<Mutex<Capture>>);

impl CapturePort for FakeCapture {
    fn start(&mut self, plan: &CaptureStart) -> Result<(), String> {
        let mut capture = self.0.lock().unwrap();
        let mut call = format!("start paused={}", plan.paused);
        if let Some(game) = &plan.game {
            let fps = plan.settings.frames_per_second;
            call += &format!(" window={} fps={fps}", game.window);
        }
        capture.calls.push(call);
        if capture.fail_start {
            return Err("no device".into());
        }
        capture.alive = true;
        Ok(())
    }

    fn stop(&mut self) {
        let mut capture = self.0.lock().unwrap();
        capture.alive = false;
        capture.calls.push("stop".into());
    }

    fn set_paused(&mut self, paused: bool) {
        self.0
            .lock()
            .unwrap()
            .calls
            .push(format!("paused={paused}"));
    }

    fn set_focus_privacy(&mut self, policy: FocusPrivacy) {
        let call = format!("privacy {policy:?}");
        self.0.lock().unwrap().calls.push(call);
    }

    fn set_channels(&mut self, settings: &RecorderSettings) {
        let record: Vec<_> = settings.channels.iter().map(|c| c.record).collect();
        self.0
            .lock()
            .unwrap()
            .calls
            .push(format!("channels {record:?}"));
    }

    fn is_masked(&self) -> bool {
        self.0.lock().unwrap().masked
    }

    fn buffered_seconds(&self) -> u32 {
        500
    }

    fn is_alive(&self) -> bool {
        self.0.lock().unwrap().alive
    }

    fn failure(&self) -> Option<String> {
        self.0.lock().unwrap().failure.clone()
    }

    fn freeze(
        &mut self,
        seconds: u32,
        partial: &Path,
        finished: &Path,
    ) -> Result<ClipWriter, String> {
        let mut capture = self.0.lock().unwrap();
        capture.calls.push(format!("save {seconds}"));
        let fail = capture.fail_save;
        let delay = capture.save_delay;
        let (partial, finished) = (partial.to_path_buf(), finished.to_path_buf());
        Ok(Box::new(move || {
            std::thread::sleep(delay);
            std::fs::create_dir_all(partial.parent().unwrap()).unwrap();
            std::fs::write(&partial, b"clip").unwrap();
            if fail {
                return Err("disk went away".into());
            }
            std::fs::rename(partial, finished).map_err(|e| e.to_string())
        }))
    }

    fn add_marker(&mut self) -> Result<(), String> {
        self.0.lock().unwrap().calls.push("marker".into());
        Ok(())
    }

    fn start_session(&mut self, partial: &Path) -> Result<(), String> {
        let mut capture = self.0.lock().unwrap();
        capture.calls.push("session start".into());
        std::fs::write(partial, b"session").map_err(|e| e.to_string())?;
        capture.session = Some(partial.to_path_buf());
        capture.session_over = false;
        Ok(())
    }

    fn session_seconds(&self) -> Option<u32> {
        let capture = self.0.lock().unwrap();
        (capture.session.is_some() && !capture.session_over).then_some(7)
    }

    fn stop_session(&mut self) -> Option<SessionWait> {
        let mut capture = self.0.lock().unwrap();
        capture.calls.push("session stop".into());
        capture.session.take()?;
        let error = capture.session_error.take();
        Some(Box::new(move || naddle_windows::SessionEnd {
            frames: 90,
            markers: vec![std::time::Duration::from_secs(3)],
            tracks: Vec::new(),
            error,
        }))
    }
}

#[derive(Clone)]
pub struct Settings(pub Arc<Mutex<V3Config>>);

impl SettingsSource for Settings {
    fn load(&self) -> Result<V3Config, StoreError> {
        Ok(self.0.lock().unwrap().clone())
    }

    fn save(&self, config: &V3Config) -> Result<(), StoreError> {
        *self.0.lock().unwrap() = config.clone();
        Ok(())
    }
}

pub struct Rig {
    pub capture: Arc<Mutex<Capture>>,
    pub settings: Settings,
    pub dir: PathBuf,
}

impl Rig {
    pub fn new(name: &str) -> Self {
        let dir =
            std::env::temp_dir().join(format!("naddle-v3-host-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let mut config = V3Config::new(dir.join("clips"));
        // Most tests are about the lifecycle, so capture needs no game to appear.
        config.defaults.capture = CaptureMode::Display("d".into());
        Self {
            capture: Arc::default(),
            settings: Settings(Arc::new(Mutex::new(config))),
            dir,
        }
    }

    pub fn lifecycle(&self) -> HostLifecycle {
        HostLifecycle::new(
            Box::new(FakeCapture(self.capture.clone())),
            Box::new(self.settings.clone()),
            RecoveryJournal::open(&self.dir.join("journal.json")).unwrap(),
        )
        .unwrap()
    }

    /// Calls made since the last look.
    pub fn calls(&self) -> Vec<String> {
        std::mem::take(&mut self.capture.lock().unwrap().calls)
    }

    /// Every file under the clip folder, by name.
    pub fn files(&self) -> Vec<String> {
        fn walk(folder: &Path, names: &mut Vec<String>) {
            for entry in std::fs::read_dir(folder).into_iter().flatten() {
                let path = entry.unwrap().path();
                if path.is_dir() {
                    walk(&path, names);
                } else {
                    names.push(path.file_name().unwrap().to_string_lossy().into_owned());
                }
            }
        }
        let mut names = Vec::new();
        walk(&self.dir.join("clips"), &mut names);
        names.sort();
        names
    }
}
