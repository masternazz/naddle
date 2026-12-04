//! When the recorder started and why it ended, in a small text file beside the settings. It holds
//! times, Naddle's own words and places in its source code; never window titles, clip names or
//! anything recorded.

use std::io::Write;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};

/// Enough for months of use. A full file starts over with its newer half.
const LIMIT: usize = 16 * 1024;

#[derive(Clone)]
pub struct RunHistory {
    path: PathBuf,
    /// The last line, so that something that fails twice a second is written once.
    last: Arc<Mutex<String>>,
}

impl RunHistory {
    pub fn new(path: PathBuf) -> Self {
        Self {
            path,
            last: Arc::default(),
        }
    }

    /// Adds a line. Failing to is not worth stopping for.
    pub fn note(&self, text: &str) {
        let mut last = self.last.lock().unwrap_or_else(|p| p.into_inner());
        if *last == text {
            return;
        }
        *last = text.into();
        let _ = self.append(text);
    }

    fn append(&self, text: &str) -> std::io::Result<()> {
        if let Some(folder) = self.path.parent() {
            std::fs::create_dir_all(folder)?;
        }
        if let Ok(old) = std::fs::read(&self.path)
            && old.len() > LIMIT
        {
            let half = &old[old.len() / 2..];
            let line = half.iter().position(|b| *b == b'\n').map_or(0, |at| at + 1);
            std::fs::write(&self.path, &half[line..])?;
        }
        let line = format!(
            "{}  {}\r\n",
            naddle_windows::local_timestamp(),
            text.replace(['\r', '\n'], " ")
        );
        std::fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.path)?
            .write_all(line.as_bytes())
    }

    /// Notes every internal error with its place in the source. Its message is left out, because
    /// it could quote what the recorder was working on.
    pub fn note_panics(&self) {
        let history = self.clone();
        let default = std::panic::take_hook();
        std::panic::set_hook(Box::new(move |info| {
            let place = info.location().map(ToString::to_string).unwrap_or_default();
            history.note(&format!("internal error at {place}"));
            default(info);
        }));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn it_notes_each_thing_once_and_stays_small() {
        let dir = std::env::temp_dir().join(format!("naddle-history-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join("recorder.log");
        let history = RunHistory::new(path.clone());
        history.note("started");
        history.note("started");
        history.note("two\nlines");
        let text = std::fs::read_to_string(&path).unwrap();
        assert_eq!(text.lines().count(), 2, "{text}");
        assert!(text.ends_with("  two lines\r\n"));
        for n in 0..2_000 {
            history.note(&format!("ended {n}"));
        }
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.len() <= LIMIT + 100, "{} bytes", text.len());
        assert!(text.ends_with("  ended 1999\r\n") && text.starts_with("20"));
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
