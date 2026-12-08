//! Opt-in local Windows Speech API (SAPI 5) voice trigger and post-clip auto-namer.
//!
//! Runs completely offline using Microsoft's in-process recognizer (`SpInprocRecognizer`) and
//! never opens a microphone unless the user explicitly enables voice clipping.

use crate::CapabilityError;
use crate::wait::Wake;
use naddle_core::{AutoNameSession, VoiceClipSettings, match_trigger_phrase, normalize_phrase};
use std::sync::Arc;
use std::sync::mpsc::{self, Receiver, Sender};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
use windows::Win32::Foundation::{WAIT_OBJECT_0, WAIT_TIMEOUT};
use windows::Win32::Media::Speech::{
    IEnumSpObjectTokens, ISpEventSource, ISpGrammarBuilder, ISpNotifySource, ISpObjectToken,
    ISpObjectTokenCategory, ISpPhrase, ISpRecoContext, ISpRecoGrammar, ISpRecoResult,
    ISpRecognizer, SPCAT_AUDIOIN, SPCAT_RECOGNIZERS, SPEI_RECOGNITION, SPEI_RESERVED1,
    SPEI_RESERVED2, SPET_LPARAM_IS_OBJECT, SPEVENT, SPGS_ENABLED, SPLO_STATIC, SPPHRASE,
    SPRAF_Active, SPRAF_TopLevel, SPRS_ACTIVE, SPRS_INACTIVE, SPRST_ACTIVE, SPRST_INACTIVE,
    SPSTATEHANDLE, SPWT_LEXICAL, SpInprocRecognizer, SpObjectToken, SpObjectTokenCategory,
};
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance, CoTaskMemFree};
use windows::Win32::System::Threading::{INFINITE, WaitForMultipleObjects};
use windows::core::{HSTRING, IUnknown, Interface, PCWSTR, PWSTR, w};

const GRAMMAR_TRIGGERS: u64 = 1;
const GRAMMAR_DICTATION: u64 = 2;
const GRAMMAR_STOP: u64 = 3;

const TRIGGER_CONFIDENCE: f32 = 0.55;
const DICTATION_TRIGGER_CONFIDENCE: f32 = 0.65;
const STOP_CONFIDENCE: f32 = 0.50;
const TRIGGER_COOLDOWN: Duration = Duration::from_secs(2);
const SP_GETWHOLEPHRASE: u32 = u32::MAX;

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
    Error(String),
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
    pub fn start(
        config: VoiceListenerConfig,
        on_event: impl Fn(VoiceEvent) + Send + 'static,
    ) -> Result<Self, String> {
        let wake = Arc::new(Wake::new().map_err(|e| format!("voice listener wake event: {e}"))?);
        let wake_thread = Arc::clone(&wake);
        let (commands, rx) = mpsc::channel();
        let (ready_tx, ready_rx) = mpsc::channel();

        let handle = thread::Builder::new()
            .name("naddle-voice-clip".into())
            .spawn(move || run_worker(config, rx, wake_thread, ready_tx, Box::new(on_event)))
            .map_err(|e| format!("could not start voice listener thread: {e}"))?;

        match ready_rx.recv() {
            Ok(Ok(())) => Ok(Self {
                commands,
                wake,
                thread: Some(handle),
            }),
            Ok(Err(err)) => {
                let _ = handle.join();
                Err(err)
            }
            Err(_) => {
                let _ = handle.join();
                Err("voice listener stopped before starting".into())
            }
        }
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
    let enumerator = unsafe { category.EnumTokens(PCWSTR::null(), PCWSTR::null()) }
        .map_err(|e| CapabilityError(format!("could not list speech recognizers: {e}")))?;
    let mut names = Vec::new();
    loop {
        let Some(token) = next_token(&enumerator) else {
            break;
        };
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
    let hr = unsafe { enumerator.Next(1, &mut token, Some(&mut fetched)) };
    if hr.is_ok() && fetched == 1 {
        token
    } else {
        None
    }
}

fn token_description(token: &ISpObjectToken) -> Option<String> {
    let ptr = unsafe { token.GetStringValue(PCWSTR::null()) }.ok()?;
    take_pwstr(ptr).filter(|s| !s.trim().is_empty())
}

fn token_id(token: &ISpObjectToken) -> Option<String> {
    let ptr = unsafe { token.GetId() }.ok()?;
    take_pwstr(ptr)
}

fn select_audio_input(device_id: Option<&str>) -> Result<ISpObjectToken, String> {
    let category = open_category(SPCAT_AUDIOIN)
        .map_err(|e| format!("no Windows speech audio input category: {e}"))?;

    if let Some(target) = device_id.filter(|s| !s.is_empty())
        && let Ok(enumerator) = unsafe { category.EnumTokens(PCWSTR::null(), PCWSTR::null()) }
    {
        let needle = target.to_ascii_lowercase();
        while let Some(token) = next_token(&enumerator) {
            if let Some(id) = token_id(&token)
                && id.to_ascii_lowercase().contains(&needle)
            {
                return Ok(token);
            }
        }
    }

    let default_pwstr = unsafe { category.GetDefaultTokenId() }
        .map_err(|_| "no default microphone is available for speech recognition".to_string())?;
    let default_id = take_pwstr(default_pwstr)
        .filter(|s| !s.is_empty())
        .ok_or_else(|| "no default microphone is available for speech recognition".to_string())?;

    let token: ISpObjectToken = unsafe { CoCreateInstance(&SpObjectToken, None, CLSCTX_ALL) }
        .map_err(|e| format!("could not open speech audio token: {e}"))?;
    let wide = HSTRING::from(default_id);
    unsafe { token.SetId(PCWSTR::null(), &wide, false) }
        .map_err(|e| format!("could not select default speech microphone: {e}"))?;
    Ok(token)
}

fn build_phrase_grammar(
    context: &ISpRecoContext,
    grammar_id: u64,
    phrases: &[String],
    active: bool,
) -> Result<ISpRecoGrammar, String> {
    let grammar = unsafe { context.CreateGrammar(grammar_id) }
        .map_err(|e| format!("could not create speech grammar: {e}"))?;
    let builder: ISpGrammarBuilder = grammar
        .cast()
        .map_err(|e| format!("speech grammar builder unavailable: {e}"))?;
    let mut state = SPSTATEHANDLE::default();
    let attrs = (SPRAF_TopLevel.0 | SPRAF_Active.0) as u32;
    unsafe { builder.GetRule(w!("phrases"), 1, attrs, true, &mut state) }
        .map_err(|e| format!("could not initialize speech rule: {e}"))?;
    for phrase in phrases {
        let wide = HSTRING::from(phrase.as_str());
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
    unsafe { builder.Commit(0) }.map_err(|e| format!("could not commit speech grammar: {e}"))?;
    unsafe { grammar.SetGrammarState(SPGS_ENABLED) }
        .map_err(|e| format!("could not enable speech grammar: {e}"))?;
    let rule_state = if active { SPRS_ACTIVE } else { SPRS_INACTIVE };
    unsafe { grammar.SetRuleState(PCWSTR::null(), std::ptr::null_mut(), rule_state) }
        .map_err(|e| format!("could not set speech rule state: {e}"))?;
    Ok(grammar)
}

struct RecognizerPipeline {
    recognizer: ISpRecognizer,
    events: ISpEventSource,
    reco_handle: windows::Win32::Foundation::HANDLE,
    triggers: ISpRecoGrammar,
    _dictation: ISpRecoGrammar,
    stop: Option<ISpRecoGrammar>,
}

impl RecognizerPipeline {
    fn create(config: &VoiceListenerConfig) -> Result<Self, String> {
        let normalized_triggers: Vec<String> = config
            .settings
            .phrases
            .iter()
            .map(|p| normalize_phrase(&p.phrase))
            .filter(|s| !s.is_empty())
            .collect();
        if normalized_triggers.is_empty() {
            return Err("add at least one voice phrase before enabling voice clipping".into());
        }

        let recognizer: ISpRecognizer = unsafe {
            CoCreateInstance(&SpInprocRecognizer, None, CLSCTX_ALL)
        }
        .map_err(|e| format!("Windows Speech Recognition is not available on this PC: {e}"))?;

        let input_token = select_audio_input(config.microphone_device.as_deref())?;
        let input_unknown: IUnknown = input_token
            .cast()
            .map_err(|e| format!("invalid speech audio input: {e}"))?;
        unsafe { recognizer.SetInput(&input_unknown, true) }
            .map_err(|e| format!("could not connect microphone to speech recognizer: {e}"))?;

        let context = unsafe { recognizer.CreateRecoContext() }
            .map_err(|e| format!("could not start speech recognition context: {e}"))?;
        let events: ISpEventSource = context
            .cast()
            .map_err(|e| format!("speech event source unavailable: {e}"))?;
        let notify: ISpNotifySource = context
            .cast()
            .map_err(|e| format!("speech notify source unavailable: {e}"))?;

        let mask = spfei(SPEI_RECOGNITION);
        unsafe { events.SetInterest(mask, mask) }
            .map_err(|e| format!("could not subscribe to speech events: {e}"))?;
        unsafe { notify.SetNotifyWin32Event() }
            .map_err(|e| format!("could not configure speech event notification: {e}"))?;
        let reco_handle = unsafe { notify.GetNotifyEventHandle() };
        if reco_handle.is_invalid() {
            return Err("speech recognizer returned an invalid event handle".into());
        }

        let triggers =
            build_phrase_grammar(&context, GRAMMAR_TRIGGERS, &normalized_triggers, true)?;

        let dictation = unsafe { context.CreateGrammar(GRAMMAR_DICTATION) }
            .map_err(|e| format!("could not create dictation grammar: {e}"))?;
        unsafe { dictation.LoadDictation(PCWSTR::null(), SPLO_STATIC) }
            .map_err(|e| format!("could not load Windows dictation grammar: {e}"))?;
        unsafe { dictation.SetGrammarState(SPGS_ENABLED) }
            .map_err(|e| format!("could not enable dictation grammar: {e}"))?;
        unsafe { dictation.SetDictationState(SPRS_ACTIVE) }
            .map_err(|e| format!("could not start dictation grammar: {e}"))?;

        let stop = if config.settings.auto_name.enabled {
            let stop_phrase = normalize_phrase(&config.settings.auto_name.stop_phrase);
            if stop_phrase.is_empty() {
                return Err("auto-name stop phrase cannot be empty".into());
            }
            Some(build_phrase_grammar(
                &context,
                GRAMMAR_STOP,
                &[stop_phrase],
                false,
            )?)
        } else {
            None
        };

        unsafe { recognizer.SetRecoState(SPRST_ACTIVE) }
            .map_err(|e| format!("could not activate speech recognizer: {e}"))?;

        Ok(Self {
            recognizer,
            events,
            reco_handle,
            triggers,
            _dictation: dictation,
            stop,
        })
    }

    fn enter_naming(&self) {
        unsafe {
            let _ = self
                .triggers
                .SetRuleState(PCWSTR::null(), std::ptr::null_mut(), SPRS_INACTIVE);
            if let Some(stop) = &self.stop {
                let _ = stop.SetRuleState(PCWSTR::null(), std::ptr::null_mut(), SPRS_ACTIVE);
            }
        }
    }

    fn enter_listening(&self) {
        unsafe {
            if let Some(stop) = &self.stop {
                let _ = stop.SetRuleState(PCWSTR::null(), std::ptr::null_mut(), SPRS_INACTIVE);
            }
            let _ = self
                .triggers
                .SetRuleState(PCWSTR::null(), std::ptr::null_mut(), SPRS_ACTIVE);
        }
    }

    fn shutdown(&self) {
        unsafe {
            let _ = self.recognizer.SetRecoState(SPRST_INACTIVE);
        }
    }
}

fn read_phrase_result(result: &ISpRecoResult) -> Option<(u64, f32, String)> {
    let phrase_iface: ISpPhrase = result.cast().ok()?;
    let phrase_ptr = unsafe { phrase_iface.GetPhrase() }.ok()?;
    let (grammar_id, confidence) = unsafe {
        let phrase: &SPPHRASE = &*phrase_ptr;
        (
            phrase.Base.ullGrammarID,
            phrase.Base.Rule.SREngineConfidence,
        )
    };
    unsafe { CoTaskMemFree(Some(phrase_ptr.cast())) };

    let mut text_ptr = PWSTR::null();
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

fn run_worker(
    config: VoiceListenerConfig,
    commands: Receiver<Command>,
    wake: Arc<Wake>,
    ready: Sender<Result<(), String>>,
    on_event: Box<dyn Fn(VoiceEvent) + Send>,
) {
    if let Err(err) = crate::com::initialise() {
        let _ = ready.send(Err(err.0));
        return;
    }
    let pipeline = match RecognizerPipeline::create(&config) {
        Ok(pipeline) => {
            let _ = ready.send(Ok(()));
            pipeline
        }
        Err(err) => {
            let _ = ready.send(Err(err));
            return;
        }
    };

    let mut mode = Mode::Listening {
        last_trigger_at: None,
    };
    let mut next_id = 1u64;
    let handles = [wake.handle(), pipeline.reco_handle];
    let timeout = Duration::from_secs(u64::from(config.settings.auto_name.timeout_seconds));

    'main: loop {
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

        let waited = unsafe { WaitForMultipleObjects(&handles, false, wait_ms) };
        if waited == WAIT_TIMEOUT {
            if let Mode::Naming { id, session, .. } = &mode {
                on_event(VoiceEvent::Named {
                    id: *id,
                    label: session.finish(),
                });
                pipeline.enter_listening();
                mode = Mode::Listening {
                    last_trigger_at: Some(Instant::now()),
                };
            }
            continue;
        }

        while let Ok(cmd) = commands.try_recv() {
            match cmd {
                Command::Stop => break 'main,
                Command::CancelNaming(cancel_id) => {
                    if let Mode::Naming { id, .. } = &mode
                        && *id == cancel_id
                    {
                        pipeline.enter_listening();
                        mode = Mode::Listening {
                            last_trigger_at: None,
                        };
                    }
                }
            }
        }

        if waited != WAIT_OBJECT_0 && waited.0 != WAIT_OBJECT_0.0 + 1 {
            on_event(VoiceEvent::Error(
                "Windows Speech Recognition event wait failed.".into(),
            ));
            break;
        }

        let mut batch = [SPEVENT::default(); 16];
        loop {
            let mut fetched = 0u32;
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
            for ev in &batch[..fetched as usize] {
                let event_id = ev._bitfield & 0xFFFF;
                let param_type = (ev._bitfield >> 16) & 0xFFFF;
                if param_type != SPET_LPARAM_IS_OBJECT.0 || ev.lParam.0 == 0 {
                    continue;
                }
                if event_id != SPEI_RECOGNITION.0 {
                    // Release any other COM object attached to a SAPI event before skipping.
                    let _ = unsafe { IUnknown::from_raw(ev.lParam.0 as *mut core::ffi::c_void) };
                    continue;
                }
                let result =
                    unsafe { ISpRecoResult::from_raw(ev.lParam.0 as *mut core::ffi::c_void) };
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
                        let confident = (grammar_id == GRAMMAR_TRIGGERS
                            && confidence >= TRIGGER_CONFIDENCE)
                            || (grammar_id == GRAMMAR_DICTATION
                                && confidence >= DICTATION_TRIGGER_CONFIDENCE);
                        if !confident {
                            continue;
                        }
                        let Some(matched) = match_trigger_phrase(&text, &config.settings.phrases)
                        else {
                            continue;
                        };
                        let id = next_id;
                        next_id += 1;
                        let auto_name = config.settings.auto_name.enabled;
                        on_event(VoiceEvent::Triggered {
                            id,
                            phrase: matched.phrase.clone(),
                            seconds: matched.seconds,
                            auto_name,
                        });
                        if auto_name {
                            pipeline.enter_naming();
                            mode = Mode::Naming {
                                id,
                                session: AutoNameSession::new(
                                    config.settings.auto_name.max_chars,
                                    &config.settings.auto_name.stop_phrase,
                                ),
                                inactivity_deadline: now + timeout,
                                hard_deadline: now + timeout * 3,
                            };
                        } else {
                            *last_trigger_at = Some(now);
                        }
                    }
                    Mode::Naming {
                        id,
                        session,
                        inactivity_deadline,
                        ..
                    } => {
                        if grammar_id == GRAMMAR_STOP && confidence >= STOP_CONFIDENCE {
                            let clip_id = *id;
                            let label = session.finish();
                            on_event(VoiceEvent::Named { id: clip_id, label });
                            pipeline.enter_listening();
                            mode = Mode::Listening {
                                last_trigger_at: Some(now),
                            };
                        } else if grammar_id == GRAMMAR_DICTATION {
                            *inactivity_deadline = now + timeout;
                            if session.push(&text) {
                                let clip_id = *id;
                                let label = session.finish();
                                on_event(VoiceEvent::Named { id: clip_id, label });
                                pipeline.enter_listening();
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

    pipeline.shutdown();
}
