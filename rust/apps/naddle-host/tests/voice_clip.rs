mod common;

use common::{FakeCapture, Rig};
use naddle_core::{LocalStore, V3Config, VoiceClipPhrase};
use naddle_host::{
    HostApp, HostPaths, NOT_INSTALLED, OTHER_VERSION, Restarts, VoiceController, VoiceFactory,
    VoiceProgram, apply_voice_clip,
};
use naddle_windows::{ShellEvent, TrayAction, VoiceEvent, VoiceListenerConfig};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

struct TestVoice {
    cancelled: Arc<Mutex<Vec<u64>>>,
}

impl VoiceController for TestVoice {
    fn cancel_naming(&self, id: u64) {
        self.cancelled.lock().unwrap().push(id);
    }
}

fn installed(factory: VoiceFactory) -> VoiceProgram {
    VoiceProgram {
        start: factory,
        stamp: Box::new(|| Some("1".into())),
    }
}

fn setup_host(rig: &Rig, config: &V3Config, pipe_suffix: &str) -> HostApp {
    LocalStore::save_atomic(&rig.dir.join("config.json"), config).unwrap();
    let paths = HostPaths {
        data: rig.dir.clone(),
        default_clip_root: rig.dir.join("clips"),
    };
    let pipe = format!(
        r"\\.\pipe\naddle-voice-test-{pipe_suffix}-{}",
        std::process::id()
    );
    HostApp::new(paths, &pipe, Box::new(FakeCapture(rig.capture.clone()))).unwrap()
}

#[tokio::test(flavor = "multi_thread")]
async fn voice_listener_is_not_started_when_disabled_by_default() {
    let rig = Rig::new("voice-off");
    let config = rig.settings.0.lock().unwrap().clone();
    assert!(!config.voice_clip.enabled);
    let app = setup_host(&rig, &config, "off");

    let starts = Arc::new(AtomicUsize::new(0));
    let starts_clone = Arc::clone(&starts);
    let factory: VoiceFactory = Box::new(move |_, _| {
        starts_clone.fetch_add(1, Ordering::SeqCst);
        Ok(Box::new(TestVoice {
            cancelled: Arc::default(),
        }))
    });

    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let script = async move {
        tokio::time::sleep(Duration::from_millis(600)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };
    let (outcome, sent) = tokio::join!(
        app.run_with_voice(
            receiver,
            |_, _| {},
            |_, _| Vec::new(),
            |_, _| {},
            installed(factory)
        ),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();
    assert_eq!(starts.load(Ordering::SeqCst), 0);
}

#[tokio::test(flavor = "multi_thread")]
async fn voice_trigger_saves_clip_and_renames_when_label_arrives_after_save() {
    let rig = Rig::new("voice-save-first");
    let mut config = rig.settings.0.lock().unwrap().clone();
    config.voice_clip.enabled = true;
    config.voice_clip.phrases = vec![VoiceClipPhrase {
        phrase: "clip that".into(),
        seconds: 45,
    }];
    let app = setup_host(&rig, &config, "save-first");

    let tx_holder: Arc<Mutex<Option<tokio::sync::mpsc::Sender<VoiceEvent>>>> = Arc::default();
    let tx_clone = Arc::clone(&tx_holder);
    let factory: VoiceFactory = Box::new(move |cfg: VoiceListenerConfig, tx| {
        assert_eq!(cfg.settings.phrases[0].seconds, 45);
        *tx_clone.lock().unwrap() = Some(tx);
        Ok(Box::new(TestVoice {
            cancelled: Arc::default(),
        }))
    });

    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let messages: Arc<Mutex<Vec<String>>> = Arc::default();
    let messages_clone = Arc::clone(&messages);
    let tray = move |_: naddle_windows::TrayView, text: Option<&str>| {
        if let Some(t) = text {
            messages_clone.lock().unwrap().push(t.to_string());
        }
    };

    let script = async move {
        while tx_holder.lock().unwrap().is_none() {
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        let tx = tx_holder.lock().unwrap().clone().unwrap();
        tx.send(VoiceEvent::Triggered {
            id: 1,
            phrase: "clip that".into(),
            seconds: 45,
            auto_name: true,
        })
        .await
        .unwrap();
        tokio::time::sleep(Duration::from_millis(200)).await;
        tx.send(VoiceEvent::Named {
            id: 1,
            label: Some("insane clutch".into()),
        })
        .await
        .unwrap();
        tokio::time::sleep(Duration::from_millis(250)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };

    let (outcome, sent) = tokio::join!(
        app.run_with_voice(
            receiver,
            tray,
            |_, _| Vec::new(),
            |_, _| {},
            installed(factory)
        ),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();

    assert!(rig.calls().iter().any(|c| c == "save 45"));
    let files = rig.files();
    assert_eq!(files, ["insane clutch.mp4"]);
    assert!(
        messages
            .lock()
            .unwrap()
            .iter()
            .any(|m| m.contains("Clip named: insane clutch"))
    );
}

#[tokio::test(flavor = "multi_thread")]
async fn voice_name_arriving_before_slow_save_finishes_still_renames_clip() {
    let rig = Rig::new("voice-name-first");
    rig.capture.lock().unwrap().save_delay = Duration::from_millis(300);
    let mut config = rig.settings.0.lock().unwrap().clone();
    config.voice_clip.enabled = true;
    let app = setup_host(&rig, &config, "name-first");

    let tx_holder: Arc<Mutex<Option<tokio::sync::mpsc::Sender<VoiceEvent>>>> = Arc::default();
    let tx_clone = Arc::clone(&tx_holder);
    let factory: VoiceFactory = Box::new(move |_, tx| {
        *tx_clone.lock().unwrap() = Some(tx);
        Ok(Box::new(TestVoice {
            cancelled: Arc::default(),
        }))
    });

    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let script = async move {
        while tx_holder.lock().unwrap().is_none() {
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        let tx = tx_holder.lock().unwrap().clone().unwrap();
        tx.send(VoiceEvent::Triggered {
            id: 7,
            phrase: "clip that".into(),
            seconds: 30,
            auto_name: true,
        })
        .await
        .unwrap();
        tokio::time::sleep(Duration::from_millis(30)).await;
        tx.send(VoiceEvent::Named {
            id: 7,
            label: Some("early name".into()),
        })
        .await
        .unwrap();
        tokio::time::sleep(Duration::from_millis(450)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };

    let (outcome, sent) = tokio::join!(
        app.run_with_voice(
            receiver,
            |_, _| {},
            |_, _| Vec::new(),
            |_, _| {},
            installed(factory)
        ),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();

    let files = rig.files();
    assert_eq!(files, ["early name.mp4"]);
}

#[tokio::test(flavor = "multi_thread")]
async fn empty_spoken_name_keeps_default_clip_name() {
    let rig = Rig::new("voice-no-name");
    let mut config = rig.settings.0.lock().unwrap().clone();
    config.voice_clip.enabled = true;
    let app = setup_host(&rig, &config, "no-name");

    let tx_holder: Arc<Mutex<Option<tokio::sync::mpsc::Sender<VoiceEvent>>>> = Arc::default();
    let tx_clone = Arc::clone(&tx_holder);
    let factory: VoiceFactory = Box::new(move |_, tx| {
        *tx_clone.lock().unwrap() = Some(tx);
        Ok(Box::new(TestVoice {
            cancelled: Arc::default(),
        }))
    });

    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let script = async move {
        while tx_holder.lock().unwrap().is_none() {
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        let tx = tx_holder.lock().unwrap().clone().unwrap();
        tx.send(VoiceEvent::Triggered {
            id: 2,
            phrase: "clip that".into(),
            seconds: 30,
            auto_name: true,
        })
        .await
        .unwrap();
        tokio::time::sleep(Duration::from_millis(150)).await;
        tx.send(VoiceEvent::Named { id: 2, label: None })
            .await
            .unwrap();
        tokio::time::sleep(Duration::from_millis(150)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };

    let (outcome, sent) = tokio::join!(
        app.run_with_voice(
            receiver,
            |_, _| {},
            |_, _| Vec::new(),
            |_, _| {},
            installed(factory)
        ),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();

    let files = rig.files();
    assert_eq!(files.len(), 1);
    assert!(files[0].starts_with("Desktop ") && files[0].ends_with(".mp4"));
}

#[tokio::test(flavor = "multi_thread")]
async fn rejected_save_cancels_auto_naming() {
    let rig = Rig::new("voice-rejected");
    rig.capture.lock().unwrap().fail_start = true;
    let mut config = rig.settings.0.lock().unwrap().clone();
    config.voice_clip.enabled = true;
    let app = setup_host(&rig, &config, "rejected");

    let tx_holder: Arc<Mutex<Option<tokio::sync::mpsc::Sender<VoiceEvent>>>> = Arc::default();
    let tx_clone = Arc::clone(&tx_holder);
    let cancelled: Arc<Mutex<Vec<u64>>> = Arc::default();
    let cancelled_clone = Arc::clone(&cancelled);
    let factory: VoiceFactory = Box::new(move |_, tx| {
        *tx_clone.lock().unwrap() = Some(tx);
        Ok(Box::new(TestVoice {
            cancelled: Arc::clone(&cancelled_clone),
        }))
    });

    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let script = async move {
        while tx_holder.lock().unwrap().is_none() {
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        let tx = tx_holder.lock().unwrap().clone().unwrap();
        tx.send(VoiceEvent::Triggered {
            id: 99,
            phrase: "clip that".into(),
            seconds: 30,
            auto_name: true,
        })
        .await
        .unwrap();
        tokio::time::sleep(Duration::from_millis(200)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };

    let (outcome, sent) = tokio::join!(
        app.run_with_voice(
            receiver,
            |_, _| {},
            |_, _| Vec::new(),
            |_, _| {},
            installed(factory)
        ),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();
    assert_eq!(*cancelled.lock().unwrap(), vec![99]);
}

#[tokio::test(flavor = "multi_thread")]
async fn a_retried_voice_problem_is_shown_once_even_if_listening_flaps() {
    let rig = Rig::new("voice-retry");
    let mut config = rig.settings.0.lock().unwrap().clone();
    config.voice_clip.enabled = true;
    let app = setup_host(&rig, &config, "retry");

    let tx_holder: Arc<Mutex<Option<tokio::sync::mpsc::Sender<VoiceEvent>>>> = Arc::default();
    let tx_clone = Arc::clone(&tx_holder);
    let factory: VoiceFactory = Box::new(move |_, tx| {
        *tx_clone.lock().unwrap() = Some(tx);
        Ok(Box::new(TestVoice {
            cancelled: Arc::default(),
        }))
    });

    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let messages: Arc<Mutex<Vec<String>>> = Arc::default();
    let messages_clone = Arc::clone(&messages);
    let tray = move |_: naddle_windows::TrayView, text: Option<&str>| {
        if let Some(t) = text {
            messages_clone.lock().unwrap().push(t.to_string());
        }
    };

    let script = async move {
        while tx_holder.lock().unwrap().is_none() {
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        let tx = tx_holder.lock().unwrap().clone().unwrap();
        let no_mic = || VoiceEvent::Error("no microphone".into());
        for event in [
            no_mic(),
            no_mic(),
            VoiceEvent::Listening { note: None },
            no_mic(),
        ] {
            tx.send(event).await.unwrap();
        }
        tokio::time::sleep(Duration::from_millis(150)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };

    let (outcome, sent) = tokio::join!(
        app.run_with_voice(
            receiver,
            tray,
            |_, _| Vec::new(),
            |_, _| {},
            installed(factory)
        ),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();
    let shown = messages.lock().unwrap();
    assert_eq!(shown.iter().filter(|m| *m == "no microphone").count(), 1);
}

async fn run_for(
    app: HostApp,
    program: VoiceProgram,
    millis: u64,
    tray: impl Fn(naddle_windows::TrayView, Option<&str>),
    watch: impl Fn() + Send,
) {
    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let script = async move {
        tokio::time::sleep(Duration::from_millis(millis)).await;
        watch();
        tokio::time::sleep(Duration::from_millis(millis)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };
    let (outcome, sent) = tokio::join!(
        app.run_with_voice(receiver, tray, |_, _| Vec::new(), |_, _| {}, program),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();
}

fn enabled_config(rig: &Rig) -> V3Config {
    let mut config = rig.settings.0.lock().unwrap().clone();
    config.voice_clip.enabled = true;
    config
}

#[tokio::test(flavor = "multi_thread")]
async fn a_missing_add_on_is_not_started_and_says_so() {
    let rig = Rig::new("voice-missing");
    let app = setup_host(&rig, &enabled_config(&rig), "missing");
    let starts = Arc::new(AtomicUsize::new(0));
    let counted = Arc::clone(&starts);
    let program = VoiceProgram {
        start: Box::new(move |_, _| {
            counted.fetch_add(1, Ordering::SeqCst);
            Err("never".into())
        }),
        stamp: Box::new(|| None),
    };
    let service = app.service();
    run_for(app, program, 700, |_, _| {}, || {}).await;
    assert_eq!(starts.load(Ordering::SeqCst), 0);
    assert_eq!(
        service.status_now().voice_clip_error.as_deref(),
        Some(NOT_INSTALLED)
    );
}

#[tokio::test(flavor = "multi_thread")]
async fn an_add_on_from_another_version_is_not_retried_until_it_changes() {
    let rig = Rig::new("voice-other");
    let app = setup_host(&rig, &enabled_config(&rig), "other");
    let starts = Arc::new(AtomicUsize::new(0));
    let counted = Arc::clone(&starts);
    let stamp = Arc::new(Mutex::new("1".to_string()));
    let read = Arc::clone(&stamp);
    let program = VoiceProgram {
        start: Box::new(move |_, _| {
            counted.fetch_add(1, Ordering::SeqCst);
            Err(OTHER_VERSION.into())
        }),
        stamp: Box::new(move || Some(read.lock().unwrap().clone())),
    };
    let service = app.service();
    let seen = Arc::clone(&starts);
    let change = Arc::clone(&stamp);
    let after_first = Arc::new(AtomicUsize::new(0));
    let recorded = Arc::clone(&after_first);
    run_for(
        app,
        program,
        1600,
        |_, _| {},
        move || {
            // Several ticks have passed with one start; now the add-on is replaced.
            recorded.store(seen.load(Ordering::SeqCst), Ordering::SeqCst);
            *change.lock().unwrap() = "2".into();
        },
    )
    .await;
    assert_eq!(after_first.load(Ordering::SeqCst), 1);
    assert_eq!(starts.load(Ordering::SeqCst), 2);
    assert_eq!(
        service.status_now().voice_clip_error.as_deref(),
        Some(OTHER_VERSION)
    );
}

struct EndingVoice(Arc<std::sync::atomic::AtomicBool>);

impl VoiceController for EndingVoice {
    fn cancel_naming(&self, _: u64) {}
    fn ended(&self) -> bool {
        self.0.load(Ordering::SeqCst)
    }
}

#[tokio::test(flavor = "multi_thread")]
async fn an_add_on_that_ends_is_started_again_only_after_the_back_off() {
    let rig = Rig::new("voice-ended");
    let app = setup_host(&rig, &enabled_config(&rig), "ended");
    let service = app.service();
    let starts = Arc::new(AtomicUsize::new(0));
    let counted = Arc::clone(&starts);
    let ended = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let flag = Arc::clone(&ended);
    let program = installed(Box::new(move |_, _| {
        counted.fetch_add(1, Ordering::SeqCst);
        Ok(Box::new(EndingVoice(Arc::clone(&flag))))
    }));
    let (_, mut rx) = tokio::sync::mpsc::channel::<VoiceEvent>(1);
    let (mut applied, mut active, mut restarts) = (None, None, Restarts::default());
    let t0 = Instant::now();
    let mut tick = |now| {
        apply_voice_clip(
            &service,
            &program,
            &mut rx,
            &mut applied,
            &mut active,
            &mut restarts,
            now,
        )
    };
    assert_eq!(tick(t0), None);
    assert_eq!(starts.load(Ordering::SeqCst), 1);
    ended.store(true, Ordering::SeqCst);
    let stopped = "Voice clipping stopped. It starts again in 5 s.";
    assert_eq!(tick(t0 + Duration::from_secs(1)).as_deref(), Some(stopped));
    assert_eq!(
        service.status_now().voice_clip_error.as_deref(),
        Some(stopped)
    );
    ended.store(false, Ordering::SeqCst);
    assert_eq!(tick(t0 + Duration::from_secs(3)), None);
    assert_eq!(starts.load(Ordering::SeqCst), 1);
    assert_eq!(tick(t0 + Duration::from_secs(7)), None);
    assert_eq!(starts.load(Ordering::SeqCst), 2);
    assert_eq!(service.status_now().voice_clip_error, None);
}

#[tokio::test(flavor = "multi_thread")]
async fn a_repeated_start_error_gives_one_message_and_a_new_one_gives_another() {
    let rig = Rig::new("voice-error-once");
    let app = setup_host(&rig, &enabled_config(&rig), "erroronce");
    let service = app.service();
    let error = Arc::new(Mutex::new("no microphone".to_string()));
    let current = Arc::clone(&error);
    let program = installed(Box::new(move |_, _| Err(current.lock().unwrap().clone())));
    let (_, mut rx) = tokio::sync::mpsc::channel::<VoiceEvent>(1);
    let (mut applied, mut active, mut restarts) = (None, None, Restarts::default());
    let t0 = Instant::now();
    let mut tick = |now| {
        apply_voice_clip(
            &service,
            &program,
            &mut rx,
            &mut applied,
            &mut active,
            &mut restarts,
            now,
        )
    };
    let first = "Voice clipping did not start: no microphone";
    assert_eq!(tick(t0).as_deref(), Some(first));
    assert_eq!(tick(t0 + Duration::from_secs(120)), None);
    *error.lock().unwrap() = "device busy".into();
    assert_eq!(
        tick(t0 + Duration::from_secs(240)).as_deref(),
        Some("Voice clipping did not start: device busy")
    );
}
