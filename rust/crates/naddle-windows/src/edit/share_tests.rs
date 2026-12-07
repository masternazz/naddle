//! The sharing export against generated clips: cuts, sound, crops, size limits, cancel.

use super::share::{Frames, Mode, bottom_up, read_rows, run_in};
use super::tests::{
    FLASHES, SECONDS, amplitude, click_centre, clicks, decode, edit, folder, fragmented, request,
    run, sound_streams, three_channels, tone,
};
use super::{clip_details, export_edit};
use crate::media_foundation::MediaFoundation;
use crate::test_clip::{Look, write_clip, write_clip_as};
use crate::video::create_device;
use naddle_core::{EditOutput, EditRequest, Shape, VideoCodec};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Instant;
use windows::Win32::Media::MediaFoundation::*;

fn share(height: u32, shape: Shape, max_megabytes: Option<u32>) -> EditOutput {
    EditOutput::Share {
        height,
        shape,
        max_megabytes,
    }
}

fn shared(keep: &[(f64, f64)], channels: usize, output: EditOutput) -> EditRequest {
    let mut asked = request(keep, vec![edit(100, true); channels]);
    asked.output = output;
    asked
}

/// Every picture of a file as top-down BGRA: its time in seconds, width, height and bytes.
fn pictures(path: &Path) -> Vec<(f64, usize, usize, Vec<u8>)> {
    let _media = MediaFoundation::start().unwrap();
    let (device, _) = create_device().unwrap();
    let source = Frames::reader(path, &device, false).unwrap();
    let up = bottom_up(&source).unwrap();
    // SAFETY: a plain read of the media type.
    let (w, h) = unsafe {
        let kind = source
            .reader
            .GetCurrentMediaType(source.video as u32)
            .unwrap();
        let size = kind.GetUINT64(&MF_MT_FRAME_SIZE).unwrap();
        ((size >> 32) as usize, (size & 0xFFFF_FFFF) as usize)
    };
    let mut out = Vec::new();
    while let Some((time, sample)) = source.read(source.video).unwrap() {
        let rows = read_rows(
            &sample,
            up,
            (w as u32, h as u32),
            (0, 0, w as u32, h as u32),
        )
        .unwrap();
        out.push((time as f64 / 1e7, w, h, rows));
    }
    out
}

/// Times of the white pictures: the first of each run.
fn whites(path: &Path) -> Vec<f64> {
    let mut found: Vec<f64> = Vec::new();
    let mut inside = false;
    for (time, w, h, rows) in pictures(path) {
        let at = ((h / 2) * w + w / 2) * 4;
        let white = rows[at..at + 3].iter().all(|&v| v > 170);
        if white && !inside {
            found.push(time);
        }
        inside = white;
    }
    found
}

/// Which colour dominates at a place in the picture, as fractions of its width and height: r, g,
/// b, k for black, or ? for anything else.
fn colour(picture: &(f64, usize, usize, Vec<u8>), across: f64, down: f64) -> char {
    let (_, w, h, rows) = picture;
    let at = ((*h as f64 * down) as usize * w + (*w as f64 * across) as usize) * 4;
    let [b, g, r] = [rows[at], rows[at + 1], rows[at + 2]];
    match (r > 130, g > 130, b > 130, r < 110, g < 110, b < 110) {
        (false, false, false, true, true, true) if r.max(g).max(b) < 50 => 'k',
        (true, _, _, _, true, true) => 'r',
        (_, true, _, true, _, true) => 'g',
        (_, _, true, true, true, _) => 'b',
        _ => '?',
    }
}

fn size_of(path: &Path) -> (usize, usize) {
    let all = pictures(path);
    (all[0].1, all[0].2)
}

fn not_there(target: &Path) -> bool {
    let mut partial = target.as_os_str().to_owned();
    partial.push(".partial");
    !target.exists() && !PathBuf::from(partial).exists()
}

#[test]
fn a_shared_clip_cuts_exactly_and_keeps_sound_with_picture_after_three_cuts() {
    let folder = folder("share-cuts");
    let path = folder.join("clip.mp4");
    // One channel of clicks, one at every flash: no mix, so the shared track is that channel.
    if !write_clip(&path, SECONDS, &FLASHES, &[clicks()]) {
        return;
    }
    three_exact_cuts(&folder, &path);
    // A recorded session is fragmented, and a seek there can land on a picture that needs others.
    let session = folder.join("session.mp4");
    fragmented(&path, &session);
    three_exact_cuts(&folder, &session);
    let _ = std::fs::remove_dir_all(&folder);
}

fn three_exact_cuts(folder: &Path, path: &Path) {
    let target = folder.join("shared.mp4");
    let _ = std::fs::remove_file(&target);
    let keep = [(0.5, 3.5), (5.2, 7.4), (8.7, 11.5)];
    let asked = shared(&keep, 1, share(232, Shape::Original, None));
    let kept = export_edit(path, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
    // The parts are the ones asked for, not moved back to keyframes.
    assert_eq!(kept, asked.keep);
    assert_eq!(sound_streams(&target), 1);
    // Flashes at 1, 3 / 7 / 9, 11 land at the cut offsets: 0.5, 2.5 / 4.8 / 5.5, 7.5.
    let expected = [0.5, 2.5, 4.8, 5.5, 7.5];
    let found = whites(&target);
    assert_eq!(found.len(), expected.len(), "{found:?}");
    let sound = decode(&target, 0);
    for (seen, want) in found.iter().zip(expected) {
        assert!(
            (seen - want).abs() < 0.035,
            "flash at {seen}, wanted {want}"
        );
        let off = (click_centre(&sound, want) - (seen + 0.005)) * 1000.0;
        println!("click {off:.2} ms from its flash at {seen:.3}");
        assert!(
            off.abs() <= 20.0,
            "click is {off:.1} ms off the picture at {want}"
        );
    }
    // The length of the sound is the length of the picture: 3 + 2.2 + 2.8 seconds.
    let seconds = sound.len() as f64 / 96_000.0;
    assert!((seconds - 8.0).abs() < 0.1, "{seconds} s of sound");
    assert!(not_there(&folder.join("nothing")));
}

#[test]
fn an_hevc_clip_can_be_shared_and_its_keyframes_are_found() {
    let folder = folder("share-hevc");
    let path = folder.join("clip.mp4");
    if !crate::test_clip::write_big_clip(&path, 6, (1280, 720), 30, true, VideoCodec::Hevc) {
        println!("no HEVC encoder here");
        return;
    }
    let keys = clip_details(&path).unwrap().keyframes;
    assert!(keys.len() == 3 && keys[0] < 0.01, "{keys:?}");
    let target = folder.join("shared.mp4");
    let asked = shared(&[(1.5, 4.5)], 1, share(720, Shape::Original, Some(8)));
    export_edit(&path, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
    assert_eq!(size_of(&target), (1280, 720));
    assert_eq!(pictures(&target).len(), 90);
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn the_shared_sound_is_one_mix_with_volume_in_mix_and_mute_applied() {
    let folder = folder("share-mix");
    let Some(clip) = three_channels(&folder, true) else {
        return;
    };
    let target = folder.join("shared.mp4");
    let mut tracks = vec![edit(100, true), edit(50, true), edit(100, true)];
    tracks[2].muted = true;
    let mut asked = request(&[(0.0, 5.0)], tracks);
    asked.output = share(232, Shape::Original, None);
    export_edit(&clip, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
    assert_eq!(sound_streams(&target), 1, "one track, not the channels");
    let mix = decode(&target, 0);
    let (low, high) = (
        amplitude(&mix, 440.0, 1.5, 2.5),
        amplitude(&mix, 880.0, 1.5, 2.5),
    );
    assert!((low / 8_000.0 - 1.0).abs() < 0.15, "Game {low}");
    assert!((high / 4_000.0 - 1.0).abs() < 0.15, "Music at half {high}");
    // Music kept out of the mix is not in the shared sound.
    let target = folder.join("shared2.mp4");
    let mut tracks = vec![edit(100, true), edit(100, false), edit(100, true)];
    tracks[2].muted = true;
    let mut asked = request(&[(0.0, 5.0)], tracks);
    asked.output = share(232, Shape::Original, None);
    export_edit(&clip, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
    let mix = decode(&target, 0);
    assert!(amplitude(&mix, 880.0, 1.5, 2.5) < 300.0);
    assert!(amplitude(&mix, 440.0, 1.5, 2.5) > 6_500.0);
    // Everything muted: no sound track at all.
    let target = folder.join("shared3.mp4");
    let mut tracks = vec![edit(100, true); 3];
    tracks.iter_mut().for_each(|t| t.muted = true);
    let mut asked = request(&[(0.0, 3.0)], tracks);
    asked.output = share(232, Shape::Original, None);
    export_edit(&clip, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
    assert_eq!(sound_streams(&target), 0);
    assert!(!whites(&target).is_empty() || !pictures(&target).is_empty());
    let _ = std::fs::remove_dir_all(&folder);
}

/// The left and the right side as two sounds, each readable by `amplitude`.
fn sides(pcm: &[i16]) -> [Vec<i16>; 2] {
    [0, 1].map(|n| pcm.chunks_exact(2).flat_map(|p| [p[n], p[n]]).collect())
}

#[test]
fn mono_and_balance_of_a_channel_reach_its_own_track_and_the_mix() {
    let folder = folder("share-mono");
    // A recording with a mix: the game at 440 Hz on both sides, a microphone at 880 Hz on the
    // left only.
    let clip = folder.join("clip.mp4");
    let mic: Vec<i16> = tone(880.0, 8_000.0)
        .chunks_exact(2)
        .flat_map(|p| [p[0], 0])
        .collect();
    if !write_clip(&clip, SECONDS, &[], &[tone(440.0, 8_000.0), mic]) {
        return;
    }
    assert_eq!(sound_streams(&clip), 3, "the mix and two channels");
    let mut game = edit(100, true);
    game.balance = 100; // right only
    let mut mic = edit(100, true);
    mic.mono = true;
    let level = |pcm: &[i16], hertz| amplitude(pcm, hertz, 1.5, 2.5);
    let check_mix = |mix: &[i16], what: &str| {
        let [left, right] = sides(mix);
        for side in [&left, &right] {
            let voice = level(side, 880.0);
            assert!((voice / 8_000.0 - 1.0).abs() < 0.15, "{what}: mic {voice}");
        }
        assert!(level(&left, 440.0) < 300.0, "{what}: game on the left");
        assert!(level(&right, 440.0) > 6_500.0, "{what}: game on the right");
    };

    let copy = folder.join("copy.mp4");
    run(&clip, &copy, &request(&[(0.0, 6.0)], vec![game, mic]));
    assert_eq!(sound_streams(&copy), 3);
    check_mix(&decode(&copy, 0), "copy mix");
    // The microphone's own track is in the middle at its level too.
    for side in sides(&decode(&copy, 2)) {
        assert!((level(&side, 880.0) / 8_000.0 - 1.0).abs() < 0.15);
    }

    let shared = folder.join("shared.mp4");
    let mut asked = request(&[(0.0, 5.0)], vec![game, mic]);
    asked.output = share(232, Shape::Original, None);
    export_edit(&clip, &shared, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
    check_mix(&decode(&shared, 0), "shared");
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn shapes_crop_where_asked_and_sizes_are_even_and_never_larger() {
    let folder = folder("share-shapes");
    let path = folder.join("clip.mp4");
    if !write_clip_as(&path, 3, &[], &[vec![0; 3 * 96_000]], Look::Bands) {
        return;
    }
    let make = |name: &str, output: EditOutput| {
        let target = folder.join(name);
        let asked = shared(&[(0.5, 2.0)], 1, output);
        export_edit(&path, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
        target
    };
    let seen = |target: &Path, spots: &[f64]| {
        let all = pictures(target);
        let middle = &all[all.len() / 2];
        spots
            .iter()
            .map(|&s| colour(middle, s, 0.25))
            .collect::<String>()
    };
    // The source is 320 x 232: a 9:16 window is 132 x 232, and 1080 is not scaled up to.
    let target = make(
        "v50.mp4",
        share(1080, Shape::Vertical { center_percent: 50 }, None),
    );
    assert_eq!(size_of(&target), (132, 232));
    assert_eq!(seen(&target, &[0.03, 0.5, 0.97]), "rgb");
    // Upright: the bands are in the top half, and the bottom is black.
    assert_eq!(colour(&pictures(&target)[10], 0.5, 0.75), 'k');
    let target = make(
        "v0.mp4",
        share(232, Shape::Vertical { center_percent: 0 }, None),
    );
    assert_eq!(seen(&target, &[0.1, 0.95]), "rg");
    let target = make(
        "v100.mp4",
        share(
            232,
            Shape::Vertical {
                center_percent: 100,
            },
            None,
        ),
    );
    assert_eq!(seen(&target, &[0.05, 0.95]), "gb");
    // Square, scaled down to 120: 232 x 232 cut from the middle.
    let target = make(
        "s50.mp4",
        share(120, Shape::Square { center_percent: 50 }, None),
    );
    assert_eq!(size_of(&target), (120, 120));
    assert_eq!(seen(&target, &[0.1, 0.5, 0.9]), "rgb");
    // The whole picture, scaled to 116 lines: height is the picture's height, width follows.
    let target = make("o116.mp4", share(116, Shape::Original, None));
    assert_eq!(size_of(&target), (160, 116));
    assert_eq!(seen(&target, &[0.1, 0.5, 0.9]), "rgb");
    let target = make("big.mp4", share(4000, Shape::Original, None));
    assert_eq!(size_of(&target), (320, 232));
    let _ = std::fs::remove_dir_all(&folder);
}

fn size(path: &Path) -> u64 {
    std::fs::metadata(path).unwrap().len()
}

#[test]
fn the_size_limit_holds_for_noise_and_for_an_easy_clip() {
    let folder = folder("share-limit");
    let noisy = folder.join("noise.mp4");
    let easy = folder.join("easy.mp4");
    let sound = || vec![tone(440.0, 8_000.0)];
    if !write_clip_as(
        &noisy,
        6,
        &[],
        &[sound()[0][..6 * 96_000].to_vec()],
        Look::Noise,
    ) || !write_clip_as(
        &easy,
        6,
        &[1.0],
        &[sound()[0][..6 * 96_000].to_vec()],
        Look::Black,
    ) {
        return;
    }
    for (name, clip) in [("noise", &noisy), ("easy", &easy)] {
        let target = folder.join(format!("{name}-shared.mp4"));
        let asked = shared(&[(0.0, 6.0)], 1, share(232, Shape::Original, Some(1)));
        export_edit(clip, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap();
        let bytes = size(&target);
        println!("{name}: {bytes} bytes of 1,000,000");
        assert!(bytes <= 1_000_000, "{name} is {bytes} bytes");
        if name == "noise" {
            assert!(bytes > 250_000, "noise wastes the room: {bytes} bytes");
        }
    }
    // Too high a first try: the export notices and encodes again, lower.
    let target = folder.join("retry.mp4");
    let asked = shared(&[(0.0, 6.0)], 1, share(232, Shape::Original, Some(1)));
    let tries = std::cell::Cell::new(0);
    run_in(
        &noisy,
        &target,
        &asked,
        &|done| {
            if done >= 1.0 {
                tries.set(tries.get() + 1);
            }
        },
        &AtomicBool::new(false),
        Mode::Graphics,
        25.0,
    )
    .unwrap();
    println!("retried: {} tries, {} bytes", tries.get(), size(&target));
    assert!(tries.get() >= 2, "it should have needed a second try");
    assert!(size(&target) <= 1_000_000);
    // A limit that cannot be met: a clear message and no file.
    let target = folder.join("never.mp4");
    let asked = shared(&[(0.0, 3.0)], 1, share(232, Shape::Original, Some(0)));
    let error = export_edit(&noisy, &target, &asked, &|_| {}, &AtomicBool::new(false)).unwrap_err();
    println!("{}", error.0);
    assert!(
        error.0.contains("Keep less") && error.0.contains("bigger"),
        "{}",
        error.0
    );
    assert!(not_there(&target));
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn cancelling_stops_within_half_a_second_and_leaves_nothing() {
    let folder = folder("share-cancel");
    let path = folder.join("clip.mp4");
    if !write_clip_as(&path, SECONDS, &[], &[clicks()], Look::Noise) {
        return;
    }
    let target = folder.join("shared.mp4");
    let asked = shared(&[(0.0, 11.0)], 1, share(232, Shape::Original, None));
    let stop = AtomicBool::new(false);
    let when = std::cell::Cell::new(None);
    let result = export_edit(
        &path,
        &target,
        &asked,
        &|_| {
            if when.get().is_none() {
                when.set(Some(Instant::now()));
                stop.store(true, Ordering::Relaxed);
            }
        },
        &stop,
    );
    let latency = when.get().unwrap().elapsed();
    println!("cancel took {latency:?}");
    assert_eq!(result.unwrap_err().0, "cancelled");
    assert!(latency.as_millis() < 500, "{latency:?}");
    assert!(not_there(&target));
    // A request that cannot be done leaves nothing either.
    let bad = shared(&[(0.0, 99.0)], 1, share(232, Shape::Original, None));
    assert!(export_edit(&path, &target, &bad, &|_| {}, &AtomicBool::new(false)).is_err());
    assert!(not_there(&target));
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn the_processor_alone_makes_the_same_clip() {
    let folder = folder("share-processor");
    let path = folder.join("clip.mp4");
    if !write_clip(&path, SECONDS, &FLASHES, &[clicks()]) {
        return;
    }
    let target = folder.join("shared.mp4");
    let asked = shared(
        &[(0.5, 3.5), (5.2, 7.4)],
        1,
        share(116, Shape::Square { center_percent: 50 }, None),
    );
    run_in(
        &path,
        &target,
        &asked,
        &|_| {},
        &AtomicBool::new(false),
        Mode::Processor,
        1.0,
    )
    .unwrap();
    assert_eq!(size_of(&target), (116, 116));
    let found = whites(&target);
    let expected = [0.5, 2.5, 4.8];
    assert_eq!(found.len(), expected.len(), "{found:?}");
    for (seen, want) in found.iter().zip(expected) {
        assert!(
            (seen - want).abs() < 0.035,
            "flash at {seen}, wanted {want}"
        );
    }
    assert_eq!(sound_streams(&target), 1);
    let _ = std::fs::remove_dir_all(&folder);
}

/// Speed of the sharing export. Run on its own, in a release build:
/// `cargo test --release -p naddle-windows --lib share_speed -- --ignored --nocapture`
#[test]
#[ignore = "slow; makes 60 second 1080p60 and 4K60 clips"]
fn share_speed() {
    let folder = folder("share-speed");
    for (label, size) in [("1080p60", (1920, 1080)), ("4K60", (3840, 2160))] {
        let path = folder.join(format!("{label}.mp4"));
        let started = Instant::now();
        if !crate::test_clip::write_big_clip(&path, 60, size, 60, true, VideoCodec::H264) {
            println!("{label}: no encoder here");
            continue;
        }
        println!(
            "{label}: made a clip in {:.1} s",
            started.elapsed().as_secs_f64()
        );
        for mode in [Mode::Graphics, Mode::Processor] {
            for (height, limit) in [(1080, None), (720, Some(20))] {
                let target = folder.join(format!("{label}-{mode:?}-{height}.mp4"));
                let _ = std::fs::remove_file(&target);
                let asked = shared(&[(0.0, 60.0)], 1, share(height, Shape::Original, limit));
                let started = Instant::now();
                let tries = std::cell::Cell::new(0);
                let result = run_in(
                    &path,
                    &target,
                    &asked,
                    &|done| {
                        if done >= 1.0 {
                            tries.set(tries.get() + 1)
                        }
                    },
                    &AtomicBool::new(false),
                    mode,
                    1.0,
                );
                let took = started.elapsed().as_secs_f64();
                println!(
                    "{label} {mode:?} to {height}p limit {limit:?}: {} in {took:.1} s = {:.2}x real time, {} tries, {} bytes",
                    if result.is_ok() { "ok" } else { "FAILED" },
                    60.0 / took,
                    tries.get(),
                    std::fs::metadata(&target).map_or(0, |m| m.len())
                );
                if let Err(error) = result {
                    println!("  {}", error.0);
                }
            }
        }
    }
    let _ = std::fs::remove_dir_all(&folder);
}
