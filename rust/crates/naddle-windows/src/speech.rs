//! Opt-in local Windows Speech API (SAPI 5) voice trigger and post-clip auto-naming.
//!
//! Runs completely offline using Microsoft's in-process recognizer (`SpInprocRecognizer`) and
//! never opens a microphone unless the user explicitly enables voice clipping. While waiting,
//! only the trigger phrases are listened for; dictation is on only while a clip is being named,
//! and the engine's voice learning is turned off so nothing is added to the Windows speech
//! profile.

use crate::CapabilityError;
use crate::wait::Wake;
use naddle_core::addons::VoiceLine;
use naddle_core::{
    AutoNameSession, VoiceClipSettings, VoiceGrammars, match_trigger_phrase, normalize_phrase,
    voice_listener_was_stable, voice_retry_delay,
};
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::mpsc::{self, Receiver, Sender};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
use windows::Win32::Foundation::{WAIT_OBJECT_0, WAIT_TIMEOUT};
use windows::Win32::Media::Speech::{
    IEnumSpObjectTokens, ISpEventSource, ISpGrammarBuilder, ISpNotifySource, ISpObjectToken,
    ISpObjectTokenCategory, ISpPhrase, ISpRecoContext, ISpRecoGrammar, ISpRecoResult,
    ISpRecognizer, SPCAT_AUDIOIN, SPCAT_RECOGNIZERS, SPEI_END_SR_STREAM, SPEI_RECOGNITION,
    SPEI_RESERVED1, SPEI_RESERVED2, SPET_LPARAM_IS_OBJECT, SPEVENT, SPGS_ENABLED, SPLO_STATIC,
    SPPHRASE, SPRAF_Active, SPRAF_TopLevel, SPRS_ACTIVE, SPRS_INACTIVE, SPRST_ACTIVE,
    SPRST_INACTIVE, SPRULESTATE, SPSTATEHANDLE, SPWT_LEXICAL, SpInprocRecognizer, SpObjectToken,
    SpObjectTokenCategory,
};
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance, CoTaskMemFree};
use windows::Win32::System::Threading::{INFINITE, WaitForMultipleObjects};
use windows::core::{HRESULT, HSTRING, IUnknown, Interface, PCWSTR, PWSTR, w};

const GRAMMAR_TRIGGERS: u64 = 1;
const GRAMMAR_DICTATION: u64 = 2;
const GRAMMAR_STOP: u64 = 3;

const TRIGGER_CONFIDENCE: f32 = 0.55;
const STOP_CONFIDENCE: f32 = 0.50;
const TRIGGER_COOLDOWN: Duration = Duration::from_secs(2);
const SP_GETWHOLEPHRASE: u32 = u32::MAX;

/// Recognizer properties (sapi.h `SPPROP_ADAPTATION_ON`, `SPPROP_PERSISTED_BACKGROUND_ADAPTATION`,
/// `SPPROP_PERSISTED_LANGUAGE_MODEL_ADAPTATION`) that make the engine learn from the voice it hears
/// and keep what it learned in the Windows speech profile. All are set to 0.
const VOICE_LEARNING: [&str; 3] = [
    "AdaptationOn",
    "PersistedBackgroundAdaptation",
    "PersistedLanguageModelAdaptation",
];

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct VoiceListenerConfig {
    pub settings: VoiceClipSettings,
    pub microphone_device: Option<String>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum VoiceEvent {
    Triggered {
        id: u64,
        phrase: String,
        seconds: u32,
        auto_name: bool,
    },
    Named {
        id: u64,
        label: Option<String>,
    },
    /// The listener is running. `note` says what did not go as configured, if anything.
    Listening {
        note: Option<String>,
    },
    /// The listener could not start or stopped working. It tries again by itself.
    Error(String),
}

impl From<VoiceEvent> for VoiceLine {
    fn from(event: VoiceEvent) -> Self {
        match event {
            VoiceEvent::Triggered {
                id,
                phrase,
                seconds,
                auto_name,
            } => Self::Triggered {
                id,
                phrase,
                seconds,
                auto_name,
            },
            VoiceEvent::Named { id, label } => Self::Named { id, label },
            VoiceEvent::Listening { note } => Self::Listening { note },
            VoiceEvent::Error(message) => Self::Error { message },
        }
    }
}

impl From<VoiceLine> for VoiceEvent {
    fn from(line: VoiceLine) -> Self {
        match line {
            VoiceLine::Triggered {
                id,
                phrase,
                seconds,
                auto_name,
            } => Self::Triggered {
                id,
                phrase,
                seconds,
                auto_name,
            },
            VoiceLine::Named { id, label } => Self::Named { id, label },
            VoiceLine::Listening { note } => Self::Listening { note },
            VoiceLine::Error { message } => Self::Error(message),
        }
    }
}

enum Command {
    CancelNaming(u64),
    Stop,
}

/// Background Windows SAPI 5 listener for configured voice clip phrases and optional auto-naming.
pub struct VoiceClipper {
    commands: Sender<Command>,
    wake: Arc<Wake>,
    thread: Option<JoinHandle<()>>,
}

impl VoiceClipper {
    /// Starts the listener thread and returns at once. The thread starts the speech engine itself
    /// and reports [`VoiceEvent::Listening`] or [`VoiceEvent::Error`]; after an error it tries
    /// again with a back-off until it is dropped.
    pub fn start(
        config: VoiceListenerConfig,
        on_event: impl Fn(VoiceEvent) + Send + 'static,
    ) -> Result<Self, String> {
        let wake = Arc::new(Wake::new().map_err(|e| format!("voice listener wake event: {e}"))?);
        let wake_thread = Arc::clone(&wake);
        let (commands, rx) = mpsc::channel();
        let handle = thread::Builder::new()
            .name("naddle-voice-clip".into())
            .spawn(move || run_worker(config, rx, wake_thread, Box::new(on_event)))
            .map_err(|e| format!("could not start voice listener thread: {e}"))?;
        Ok(Self {
            commands,
            wake,
            thread: Some(handle),
        })
    }

    pub fn cancel_naming(&self, id: u64) {
        let _ = self.commands.send(Command::CancelNaming(id));
        self.wake.set();
    }
}

impl Drop for VoiceClipper {
    fn drop(&mut self) {
        let _ = self.commands.send(Command::Stop);
        self.wake.set();
        if let Some(handle) = self.thread.take() {
            let _ = handle.join();
        }
    }
}

/// Lists installed Windows Speech API desktop recognizers (metadata only, opens no microphone).
pub fn recognizers() -> Result<Vec<String>, CapabilityError> {
    crate::com::initialise()?;
    let category = open_category(SPCAT_RECOGNIZERS)
        .map_err(|e| CapabilityError(format!("speech recognizers unavailable: {e}")))?;
    // SAFETY: null filters list every token of a category this function owns.
    let enumerator = unsafe { category.EnumTokens(PCWSTR::null(), PCWSTR::null()) }
        .map_err(|e| CapabilityError(format!("could not list speech recognizers: {e}")))?;
    let mut names = Vec::new();
    while let Some(token) = next_token(&enumerator) {
        if let Some(desc) = token_description(&token) {
            names.push(desc);
        }
    }
    Ok(names)
}

enum Mode {
    Listening {
        last_trigger_at: Option<Instant>,
    },
    Naming {
        id: u64,
        session: AutoNameSession,
        inactivity_deadline: Instant,
        hard_deadline: Instant,
    },
}

fn spfei(event: windows::Win32::Media::Speech::SPEVENTENUM) -> u64 {
    (1u64 << (event.0 as u32))
        | (1u64 << (SPEI_RESERVED1.0 as u32))
        | (1u64 << (SPEI_RESERVED2.0 as u32))
}

fn take_pwstr(ptr: PWSTR) -> Option<String> {
    if ptr.is_null() {
        return None;
    }
    // SAFETY: `ptr` was allocated with CoTaskMemAlloc by SAPI; we read and immediately free it.
    unsafe {
        let text = ptr.to_string().ok();
        CoTaskMemFree(Some(ptr.0.cast()));
        text
    }
}

fn open_category(id: PCWSTR) -> windows::core::Result<ISpObjectTokenCategory> {
    // SAFETY: creating a system COM class and pointing it at a static SAPI category ID.
    unsafe {
        let cat: ISpObjectTokenCategory =
            CoCreateInstance(&SpObjectTokenCategory, None, CLSCTX_ALL)?;
        cat.SetId(id, false)?;
        Ok(cat)
    }
}

fn next_token(enumerator: &IEnumSpObjectTokens) -> Option<ISpObjectToken> {
    let mut token = None;
    let mut fetched = 0u32;
    // SAFETY: asks for one token into a single writable slot.
    let hr = unsafe { enumerator.Next(1, &mut token, Some(&mut fetched)) };
    if hr.is_ok() && fetched == 1 {
        token
    } else {
        None
    }
}

fn token_description(token: &ISpObjectToken) -> Option<String> {
    // SAFETY: a null value name reads the default value; the string is freed by `take_pwstr`.
    let ptr = unsafe { token.GetStringValue(PCWSTR::null()) }.ok()?;
    take_pwstr(ptr).filter(|s| !s.trim().is_empty())
}

fn token_id(token: &ISpObjectToken) -> Option<String> {
    // SAFETY: the string is allocated by SAPI and freed by `take_pwstr`.
    let ptr = unsafe { token.GetId() }.ok()?;
    take_pwstr(ptr)
}

/// The microphone to listen to, and a note when the chosen one was not found.
fn select_audio_input(device_id: Option<&str>) -> Result<(ISpObjectToken, Option<String>), String> {
    let category = open_category(SPCAT_AUDIOIN)
        .map_err(|e| format!("no Windows speech audio input category: {e}"))?;

    let mut note = None;
    if let Some(target) = device_id.filter(|s| !s.is_empty()) {
        // SAFETY: null filters list every token of a category this function owns.
        if let Ok(enumerator) = unsafe { category.EnumTokens(PCWSTR::null(), PCWSTR::null()) } {
            let needle = target.to_ascii_lowercase();
            while let Some(token) = next_token(&enumerator) {
                if let Some(id) = token_id(&token)
                    && id.to_ascii_lowercase().contains(&needle)
                {
                    return Ok((token, None));
                }
            }
        }
        note = Some(
            "The chosen microphone was not found, so voice clipping listens to the Windows \
             default microphone."
                .to_string(),
        );
    }

    // SAFETY: the string is allocated by SAPI and freed by `take_pwstr`.
    let default_pwstr = unsafe { category.GetDefaultTokenId() }
        .map_err(|_| "no default microphone is available for speech recognition".to_string())?;
    let default_id = take_pwstr(default_pwstr)
        .filter(|s| !s.is_empty())
        .ok_or_else(|| "no default microphone is available for speech recognition".to_string())?;

    // SAFETY: creating a system COM class.
    let token: ISpObjectToken = unsafe { CoCreateInstance(&SpObjectToken, None, CLSCTX_ALL) }
        .map_err(|e| format!("could not open speech audio token: {e}"))?;
    let wide = HSTRING::from(default_id);
    // SAFETY: `wide` is a NUL-terminated string that outlives the call.
    unsafe { token.SetId(PCWSTR::null(), &wide, false) }
        .map_err(|e| format!("could not select default speech microphone: {e}"))?;
    Ok((token, note))
}

fn rule_state(on: bool) -> SPRULESTATE {
    if on { SPRS_ACTIVE } else { SPRS_INACTIVE }
}

fn set_rules(grammar: &ISpRecoGrammar, on: bool) -> Result<(), String> {
    // SAFETY: a null rule name switches every top-level rule of a grammar the caller owns.
    unsafe { grammar.SetRuleState(PCWSTR::null(), std::ptr::null_mut(), rule_state(on)) }
        .map_err(|e| format!("could not switch voice phrases: {e}"))
}

/// Builds a grammar of `phrases`. Its rules stay off until [`RecognizerPipeline::set_grammars`].
fn build_phrase_grammar(
    context: &ISpRecoContext,
    grammar_id: u64,
    phrases: &[String],
) -> Result<ISpRecoGrammar, String> {
    // SAFETY: a new grammar on a context the caller owns.
    let grammar = unsafe { context.CreateGrammar(grammar_id) }
        .map_err(|e| format!("could not create speech grammar: {e}"))?;
    let builder: ISpGrammarBuilder = grammar
        .cast()
        .map_err(|e| format!("speech grammar builder unavailable: {e}"))?;
    let mut state = SPSTATEHANDLE::default();
    let attrs = (SPRAF_TopLevel.0 | SPRAF_Active.0) as u32;
    // SAFETY: the rule name is static and `state` is writable.
    unsafe { builder.GetRule(w!("phrases"), 1, attrs, true, &mut state) }
        .map_err(|e| format!("could not initialize speech rule: {e}"))?;
    for phrase in phrases {
        let wide = HSTRING::from(phrase.as_str());
        // SAFETY: `state` came from GetRule above; the strings outlive the call and no property
        // info is attached.
        unsafe {
            builder.AddWordTransition(
                state,
                SPSTATEHANDLE::default(),
                &wide,
                w!(" "),
                SPWT_LEXICAL,
                1.0,
                std::ptr::null(),
            )
        }
        .map_err(|e| format!("could not add voice phrase \"{phrase}\": {e}"))?;
    }
    // SAFETY: plain calls on the grammar built above.
    unsafe { builder.Commit(0) }.map_err(|e| format!("could not commit speech grammar: {e}"))?;
    // SAFETY: as above.
    unsafe { grammar.SetGrammarState(SPGS_ENABLED) }
        .map_err(|e| format!("could not enable speech grammar: {e}"))?;
    set_rules(&grammar, false)?;
    Ok(grammar)
}

struct RecognizerPipeline {
    recognizer: ISpRecognizer,
    events: ISpEventSource,
    reco_handle: windows::Win32::Foundation::HANDLE,
    triggers: ISpRecoGrammar,
    /// Loaded only with auto-naming on, and active only while a clip is being named.
    dictation: Option<ISpRecoGrammar>,
    stop: Option<ISpRecoGrammar>,
}

impl RecognizerPipeline {
    /// Starts the engine, and returns it with a note on anything that did not go as configured.
    fn create(config: &VoiceListenerConfig) -> Result<(Self, Option<String>), String> {
        let normalized_triggers: Vec<String> = config
            .settings
            .phrases
            .iter()
            .map(|p| normalize_phrase(&p.phrase))
            .filter(|s| !s.is_empty())
            .collect();

        // SAFETY: creating a system COM class.
        let recognizer: ISpRecognizer = unsafe {
            CoCreateInstance(&SpInprocRecognizer, None, CLSCTX_ALL)
        }
        .map_err(|e| format!("Windows Speech Recognition is not available on this PC: {e}"))?;

        let (input_token, mic_note) = select_audio_input(config.microphone_device.as_deref())?;
        let mut notes: Vec<String> = mic_note.into_iter().collect();
        let input_unknown: IUnknown = input_token
            .cast()
            .map_err(|e| format!("invalid speech audio input: {e}"))?;
        // SAFETY: the token outlives the call; the recognizer keeps its own reference.
        unsafe { recognizer.SetInput(&input_unknown, true) }
            .map_err(|e| format!("could not connect microphone to speech recognizer: {e}"))?;

        // SAFETY: a new context on the recognizer created above.
        let context = unsafe { recognizer.CreateRecoContext() }
            .map_err(|e| format!("could not start speech recognition context: {e}"))?;

        // The engine is loaded once a context exists. Voice learning is turned off so nothing is
        // kept in the Windows speech profile; a refused property is reported, not fatal. An
        // engine that does not know a property answers S_FALSE, which is not an error, so each
        // one is read back.
        let refused: Vec<&str> = VOICE_LEARNING
            .into_iter()
            .filter(|name| {
                let wide = HSTRING::from(*name);
                let mut value = 1;
                // SAFETY: `wide` outlives both calls and `value` is a writable i32.
                let failed = unsafe {
                    recognizer.SetPropertyNum(&wide, 0).is_err()
                        || recognizer.GetPropertyNum(&wide, &mut value).is_err()
                };
                failed || value != 0
            })
            .collect();
        if !refused.is_empty() {
            notes.push(format!(
                "Windows did not turn off its voice learning ({}).",
                refused.join(", ")
            ));
        }

        let events: ISpEventSource = context
            .cast()
            .map_err(|e| format!("speech event source unavailable: {e}"))?;
        let notify: ISpNotifySource = context
            .cast()
            .map_err(|e| format!("speech notify source unavailable: {e}"))?;

        // A failed audio stream (an unplugged microphone) ends the stream with an error.
        let mask = spfei(SPEI_RECOGNITION) | (1u64 << (SPEI_END_SR_STREAM.0 as u32));
        // SAFETY: plain calls on the context created above.
        unsafe { events.SetInterest(mask, mask) }
            .map_err(|e| format!("could not subscribe to speech events: {e}"))?;
        // SAFETY: as above.
        unsafe { notify.SetNotifyWin32Event() }
            .map_err(|e| format!("could not configure speech event notification: {e}"))?;
        // SAFETY: the handle belongs to the context, which this pipeline keeps alive.
        let reco_handle = unsafe { notify.GetNotifyEventHandle() };
        if reco_handle.is_invalid() {
            return Err("speech recognizer returned an invalid event handle".into());
        }

        let triggers = build_phrase_grammar(&context, GRAMMAR_TRIGGERS, &normalized_triggers)?;

        let (dictation, stop) = if config.settings.auto_name.enabled {
            let stop_phrase = normalize_phrase(&config.settings.auto_name.stop_phrase);
            // SAFETY: a new grammar on the context created above.
            let dictation = unsafe { context.CreateGrammar(GRAMMAR_DICTATION) }
                .map_err(|e| format!("could not create dictation grammar: {e}"))?;
            // SAFETY: a null topic loads the default dictation; it stays off until naming.
            unsafe { dictation.LoadDictation(PCWSTR::null(), SPLO_STATIC) }
                .map_err(|e| format!("could not load Windows dictation grammar: {e}"))?;
            // SAFETY: as above.
            unsafe { dictation.SetGrammarState(SPGS_ENABLED) }
                .map_err(|e| format!("could not enable dictation grammar: {e}"))?;
            let stop = build_phrase_grammar(&context, GRAMMAR_STOP, &[stop_phrase])?;
            (Some(dictation), Some(stop))
        } else {
            (None, None)
        };

        let pipeline = Self {
            recognizer,
            events,
            reco_handle,
            triggers,
            dictation,
            stop,
        };
        pipeline.set_grammars(VoiceGrammars::for_mode(
            config.settings.auto_name.enabled,
            false,
        ))?;
        // SAFETY: a plain state change on the recognizer this pipeline owns.
        unsafe { pipeline.recognizer.SetRecoState(SPRST_ACTIVE) }
            .map_err(|e| format!("could not activate speech recognizer: {e}"))?;

        let note = (!notes.is_empty()).then(|| notes.join(" "));
        Ok((pipeline, note))
    }

    /// Switches grammars on and off. Whatever goes off does so first, so dictation never runs
    /// beside the trigger phrases.
    fn set_grammars(&self, live: VoiceGrammars) -> Result<(), String> {
        for on in [false, true] {
            if live.triggers == on {
                set_rules(&self.triggers, on)?;
            }
            if let Some(stop) = &self.stop
                && live.stop == on
            {
                set_rules(stop, on)?;
            }
            if let Some(dictation) = &self.dictation
                && live.dictation == on
            {
                // SAFETY: a plain state change on a grammar this pipeline owns.
                unsafe { dictation.SetDictationState(rule_state(on)) }
                    .map_err(|e| format!("could not switch dictation: {e}"))?;
            }
        }
        Ok(())
    }

    fn shutdown(&self) {
        // SAFETY: a plain state change on the recognizer this pipeline owns.
        unsafe {
            let _ = self.recognizer.SetRecoState(SPRST_INACTIVE);
        }
    }
}

fn read_phrase_result(result: &ISpRecoResult) -> Option<(u64, f32, String)> {
    let phrase_iface: ISpPhrase = result.cast().ok()?;
    // SAFETY: SAPI allocates the phrase with CoTaskMemAlloc; it is read once and freed below.
    let phrase_ptr = unsafe { phrase_iface.GetPhrase() }.ok()?;
    // SAFETY: as above; the pointer is valid until it is freed.
    let (grammar_id, confidence) = unsafe {
        let phrase: &SPPHRASE = &*phrase_ptr;
        (
            phrase.Base.ullGrammarID,
            phrase.Base.Rule.SREngineConfidence,
        )
    };
    // SAFETY: frees the phrase allocated above, which is no longer used.
    unsafe { CoTaskMemFree(Some(phrase_ptr.cast())) };

    let mut text_ptr = PWSTR::null();
    // SAFETY: `text_ptr` is writable; the text is freed by `take_pwstr`.
    if unsafe {
        phrase_iface.GetText(
            SP_GETWHOLEPHRASE,
            SP_GETWHOLEPHRASE,
            true,
            &mut text_ptr,
            None,
        )
    }
    .is_err()
    {
        return None;
    }
    let text = take_pwstr(text_ptr)?;
    Some((grammar_id, confidence, text))
}

/// Trigger ids are unique across listeners, so a clip still being named is never confused with a new one.
static NEXT_TRIGGER_ID: AtomicU64 = AtomicU64::new(1);

fn next_trigger_id() -> u64 {
    NEXT_TRIGGER_ID.fetch_add(1, Ordering::Relaxed)
}

/// Starts the engine and listens; after a failure it waits, then tries again, until stopped.
fn run_worker(
    config: VoiceListenerConfig,
    commands: Receiver<Command>,
    wake: Arc<Wake>,
    on_event: Box<dyn Fn(VoiceEvent) + Send>,
) {
    if let Err(err) = crate::com::initialise() {
        on_event(VoiceEvent::Error(err.0));
        return;
    }
    let mut failures = 0u32;
    loop {
        let problem = match RecognizerPipeline::create(&config) {
            Ok((pipeline, note)) => {
                on_event(VoiceEvent::Listening { note });
                let started = Instant::now();
                let ended = listen(&pipeline, &config, &commands, &wake, on_event.as_ref());
                pipeline.shutdown();
                // A microphone that fails right after the engine starts keeps the backoff.
                if voice_listener_was_stable(started.elapsed()) {
                    failures = 0;
                }
                match ended {
                    Some(problem) => problem,
                    None => return,
                }
            }
            Err(problem) => problem,
        };
        on_event(VoiceEvent::Error(format!(
            "Voice clipping is not listening: {}. Naddle keeps trying while it is on.",
            problem.trim_end_matches('.')
        )));
        if stop_requested(&commands, &wake, voice_retry_delay(failures)) {
            return;
        }
        failures = failures.saturating_add(1);
    }
}

/// Waits `delay` unless the listener is told to stop first; true if it was.
fn stop_requested(commands: &Receiver<Command>, wake: &Wake, delay: Duration) -> bool {
    let until = Instant::now() + delay;
    loop {
        // With the engine down there is no naming to cancel.
        if commands.try_iter().any(|cmd| matches!(cmd, Command::Stop)) {
            return true;
        }
        let left = until.saturating_duration_since(Instant::now());
        if left.is_zero() || !wake.wait(left) {
            return false;
        }
    }
}

/// Listens until told to stop (`None`) or until the engine fails (the problem).
fn listen(
    pipeline: &RecognizerPipeline,
    config: &VoiceListenerConfig,
    commands: &Receiver<Command>,
    wake: &Wake,
    on_event: &dyn Fn(VoiceEvent),
) -> Option<String> {
    let auto_name = config.settings.auto_name.enabled;
    let waiting = VoiceGrammars::for_mode(auto_name, false);
    let mut mode = Mode::Listening {
        last_trigger_at: None,
    };
    let handles = [wake.handle(), pipeline.reco_handle];
    let timeout = Duration::from_secs(u64::from(config.settings.auto_name.timeout_seconds));

    // Ends naming (with whatever was said), so the name is never left waiting, and turns
    // dictation off again.
    let end_naming = |mode: &Mode| -> Result<(), String> {
        if let Mode::Naming { id, session, .. } = mode {
            on_event(VoiceEvent::Named {
                id: *id,
                label: session.finish(),
            });
        }
        pipeline.set_grammars(waiting)
    };

    loop {
        let wait_ms = match &mode {
            Mode::Listening { .. } => INFINITE,
            Mode::Naming {
                inactivity_deadline,
                hard_deadline,
                ..
            } => {
                let deadline = (*inactivity_deadline).min(*hard_deadline);
                let remaining = deadline.saturating_duration_since(Instant::now());
                remaining.as_millis().clamp(1, u128::from(u32::MAX - 1)) as u32
            }
        };

        // SAFETY: both handles stay open while `wake` and `pipeline` are alive.
        let waited = unsafe { WaitForMultipleObjects(&handles, false, wait_ms) };
        if waited == WAIT_TIMEOUT {
            if matches!(mode, Mode::Naming { .. }) {
                if let Err(problem) = end_naming(&mode) {
                    return Some(problem);
                }
                mode = Mode::Listening {
                    last_trigger_at: Some(Instant::now()),
                };
            }
            continue;
        }

        for cmd in commands.try_iter() {
            match cmd {
                Command::Stop => return None,
                Command::CancelNaming(cancel_id) => {
                    if let Mode::Naming { id, .. } = &mode
                        && *id == cancel_id
                    {
                        if let Err(problem) = pipeline.set_grammars(waiting) {
                            return Some(problem);
                        }
                        mode = Mode::Listening {
                            last_trigger_at: None,
                        };
                    }
                }
            }
        }

        if waited != WAIT_OBJECT_0 && waited.0 != WAIT_OBJECT_0.0 + 1 {
            let _ = end_naming(&mode);
            return Some("Windows Speech Recognition event wait failed".into());
        }

        let mut batch = [SPEVENT::default(); 16];
        loop {
            let mut fetched = 0u32;
            // SAFETY: `batch` has room for `batch.len()` events and `fetched` is writable.
            if unsafe {
                pipeline
                    .events
                    .GetEvents(batch.len() as u32, batch.as_mut_ptr(), &mut fetched)
            }
            .is_err()
                || fetched == 0
            {
                break;
            }
            // Own every event object now, so an early return releases the rest of the batch.
            let objects: Vec<Option<IUnknown>> = batch[..fetched as usize]
                .iter()
                .map(|ev| {
                    let param_type = (ev._bitfield >> 16) & 0xFFFF;
                    (param_type == SPET_LPARAM_IS_OBJECT.0 && ev.lParam.0 != 0)
                        // SAFETY: an object event owns one reference, which this takes over.
                        .then(|| unsafe {
                            IUnknown::from_raw(ev.lParam.0 as *mut core::ffi::c_void)
                        })
                })
                .collect();
            for (ev, object) in batch[..fetched as usize].iter().zip(objects) {
                let event_id = ev._bitfield & 0xFFFF;
                if event_id == SPEI_END_SR_STREAM.0 {
                    // lParam carries the stream's HRESULT.
                    let hr = HRESULT(ev.lParam.0 as i32);
                    if hr.is_err() {
                        let _ = end_naming(&mode);
                        let why = windows::core::Error::from(hr);
                        return Some(format!("the microphone stopped: {why}"));
                    }
                    continue;
                }
                // Other objects are released when `object` drops.
                let Some(object) = object.filter(|_| event_id == SPEI_RECOGNITION.0) else {
                    continue;
                };
                let Ok(result) = object.cast::<ISpRecoResult>() else {
                    continue;
                };
                let Some((grammar_id, confidence, text)) = read_phrase_result(&result) else {
                    continue;
                };

                let now = Instant::now();
                match &mut mode {
                    Mode::Listening { last_trigger_at } => {
                        if last_trigger_at
                            .is_some_and(|prev| now.duration_since(prev) < TRIGGER_COOLDOWN)
                        {
                            continue;
                        }
                        if grammar_id != GRAMMAR_TRIGGERS || confidence < TRIGGER_CONFIDENCE {
                            continue;
                        }
                        let Some(matched) = match_trigger_phrase(&text, &config.settings.phrases)
                        else {
                            continue;
                        };
                        // Unique for the whole process, so a replaced listener never reuses an id.
                        let id = next_trigger_id();
                        on_event(VoiceEvent::Triggered {
                            id,
                            phrase: matched.phrase.clone(),
                            seconds: matched.seconds,
                            auto_name,
                        });
                        if auto_name {
                            mode = Mode::Naming {
                                id,
                                session: AutoNameSession::new(
                                    config.settings.auto_name.max_chars,
                                    &config.settings.auto_name.stop_phrase,
                                ),
                                inactivity_deadline: now + timeout,
                                hard_deadline: now + timeout * 3,
                            };
                            if let Err(problem) =
                                pipeline.set_grammars(VoiceGrammars::for_mode(auto_name, true))
                            {
                                let _ = end_naming(&mode);
                                return Some(problem);
                            }
                        } else {
                            *last_trigger_at = Some(now);
                        }
                    }
                    Mode::Naming {
                        session,
                        inactivity_deadline,
                        ..
                    } => {
                        let done = if grammar_id == GRAMMAR_STOP && confidence >= STOP_CONFIDENCE {
                            true
                        } else if grammar_id == GRAMMAR_DICTATION {
                            *inactivity_deadline = now + timeout;
                            session.push(&text)
                        } else {
                            false
                        };
                        if done {
                            if let Err(problem) = end_naming(&mode) {
                                return Some(problem);
                            }
                            mode = Mode::Listening {
                                last_trigger_at: Some(now),
                            };
                        }
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{VoiceEvent, VoiceLine, next_trigger_id};

    #[test]
    fn every_event_survives_the_line_form() {
        let events = [
            VoiceEvent::Triggered {
                id: 1,
                phrase: "clip that".into(),
                seconds: 30,
                auto_name: true,
            },
            VoiceEvent::Named {
                id: 1,
                label: Some("ace".into()),
            },
            VoiceEvent::Named { id: 2, label: None },
            VoiceEvent::Listening {
                note: Some("n".into()),
            },
            VoiceEvent::Listening { note: None },
            VoiceEvent::Error("boom".into()),
        ];
        for event in events {
            assert_eq!(VoiceEvent::from(VoiceLine::from(event.clone())), event);
        }
    }

    #[test]
    fn trigger_ids_are_never_reused() {
        let first = next_trigger_id();
        assert!(next_trigger_id() > first);
    }
}
