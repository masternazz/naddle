//! The editor engine against clips made from tones, clicks and flashes.

use super::details::{by_seeking, clip_details_by_scanning, is_fragmented};
use super::{Source, clip_details, export_edit, track_preview};
use crate::media_foundation::MediaFoundation;
use crate::test_clip::write_clip;
use naddle_core::{ClipInfo, ClipTrack, EditOutput, EditRequest, KeepRange, TrackEdit, write_info};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use windows::Win32::Media::MediaFoundation::*;

pub(super) const SECONDS: u32 = 12;
pub(super) const FLASHES: [f64; 6] = [1.0, 3.0, 5.0, 7.0, 9.0, 11.0];

pub(super) fn folder(name: &str) -> PathBuf {
    let folder = std::env::temp_dir().join(format!("naddle-v3-edit-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&folder);
    std::fs::create_dir_all(&folder).unwrap();
    folder
}

pub(super) fn tone(hertz: f32, amplitude: f32) -> Vec<i16> {
    (0..SECONDS as usize * 48_000)
        .flat_map(|n| {
            let v =
                ((n as f32 * hertz * std::f32::consts::TAU / 48_000.0).sin() * amplitude) as i16;
            [v, v]
        })
        .collect()
}

/// A 10 ms burst of 1 kHz at each flash.
pub(super) fn clicks() -> Vec<i16> {
    let mut pcm = vec![0i16; SECONDS as usize * 96_000];
    for time in FLASHES {
        for n in 0..480 {
            let v = ((n as f32 * std::f32::consts::TAU / 48.0).sin() * 20_000.0) as i16;
            let at = ((time * 48_000.0) as usize + n) * 2;
            pcm[at] = v;
            pcm[at + 1] = v;
        }
    }
    pcm
}

pub(super) fn names(names: &[&str]) -> Vec<ClipTrack> {
    names
        .iter()
        .map(|name| ClipTrack {
            name: (*name).into(),
            in_mix: true,
            volume_percent: 100,
        })
        .collect()
}

/// Game 440 Hz, Music 880 Hz, Clicks; with a mix. None where this PC cannot make video.
pub(super) fn three_channels(folder: &Path, with_info: bool) -> Option<PathBuf> {
    let path = folder.join("clip.mp4");
    let channels = [tone(440.0, 8_000.0), tone(880.0, 8_000.0), clicks()];
    if !write_clip(&path, SECONDS, &FLASHES, &channels) {
        return None;
    }
    if with_info {
        let tracks = names(&["Game", "Music", "Clicks"]);
        write_info(
            &path,
            &ClipInfo {
                markers: vec![],
                tracks,
                ..ClipInfo::default()
            },
        )
        .unwrap();
    }
    Some(path)
}

pub(super) fn edit(volume_percent: u16, in_mix: bool) -> TrackEdit {
    TrackEdit {
        volume_percent,
        in_mix,
        muted: false,
        clean_voice: false,
        mono: false,
        balance: 0,
    }
}

pub(super) fn request(keep: &[(f64, f64)], tracks: Vec<TrackEdit>) -> EditRequest {
    EditRequest {
        keep: keep
            .iter()
            .map(|&(start, end)| KeepRange { start, end })
            .collect(),
        tracks,
        output: EditOutput::Copy,
    }
}

pub(super) fn run(clip: &Path, target: &Path, request: &EditRequest) -> Vec<KeepRange> {
    export_edit(clip, target, request, &|_| {}, &AtomicBool::new(false)).unwrap()
}

/// Sound streams of a file.
pub(super) fn sound_streams(path: &Path) -> usize {
    let _media = MediaFoundation::start().unwrap();
    Source::open(path).unwrap().sound.len()
}

/// Every frame of a sound stream laid out by its time stamps, read the plain way.
pub(super) fn decode(path: &Path, sound: usize) -> Vec<i16> {
    let _media = MediaFoundation::start().unwrap();
    let source = Source::open(path).unwrap();
    let stream = source.sound[sound];
    source.select(&[stream], false).unwrap();
    let mut pcm: Vec<i16> = Vec::new();
    while let Some((time, sample)) = source.read(stream).unwrap() {
        let at = ((time as f64 / 1e7 * 48_000.0).round() as usize) * 2;
        // SAFETY: the locked pointer is valid for `length` bytes until Unlock.
        unsafe {
            let buffer = sample.ConvertToContiguousBuffer().unwrap();
            let (mut start, mut length) = (std::ptr::null_mut(), 0);
            buffer.Lock(&mut start, None, Some(&mut length)).unwrap();
            let bytes = std::slice::from_raw_parts(start, length as usize);
            pcm.resize(pcm.len().max(at + bytes.len() / 2), 0);
            for (n, pair) in bytes.chunks_exact(2).enumerate() {
                pcm[at + n] = i16::from_le_bytes([pair[0], pair[1]]);
            }
            buffer.Unlock().unwrap();
        }
    }
    pcm
}

/// Amplitude of `hertz` in the left side of `pcm` from `from` to `to` seconds.
pub(super) fn amplitude(pcm: &[i16], hertz: f64, from: f64, to: f64) -> f64 {
    let (a, b) = ((from * 48_000.0) as usize, (to * 48_000.0) as usize);
    let (mut re, mut im) = (0.0, 0.0);
    for n in a..b {
        let angle = std::f64::consts::TAU * hertz * (n - a) as f64 / 48_000.0;
        let v = f64::from(pcm[n * 2]);
        re += v * angle.cos();
        im += v * angle.sin();
    }
    2.0 * (re * re + im * im).sqrt() / (b - a) as f64
}

pub(super) fn rms(pcm: &[i16]) -> f64 {
    (pcm.iter().map(|&s| f64::from(s).powi(2)).sum::<f64>() / pcm.len().max(1) as f64).sqrt()
}

/// Where the 10 ms bursts are: the centre of the energy in each stretch around `expected`.
pub(super) fn click_centre(pcm: &[i16], expected: f64) -> f64 {
    let (a, b) = (
        ((expected - 0.1).max(0.0) * 48_000.0) as usize,
        ((expected + 0.15) * 48_000.0) as usize,
    );
    let (mut weighted, mut total) = (0.0, 0.0);
    for n in a..b.min(pcm.len() / 2) {
        let e = f64::from(pcm[n * 2]).powi(2);
        weighted += e * n as f64 / 48_000.0;
        total += e;
    }
    weighted / total.max(1.0)
}

/// Times of the white frames: the first of each run of unusually big pictures that are not keyframes.
pub(super) fn flashes_in(path: &Path) -> Vec<f64> {
    let _media = MediaFoundation::start().unwrap();
    let source = Source::open(path).unwrap();
    source.select(&[source.video], true).unwrap();
    let mut frames = Vec::new();
    while let Some((time, sample)) = source.read(source.video).unwrap() {
        // SAFETY: the sample was just returned by the reader.
        let (size, clean) = unsafe {
            (
                sample.GetTotalLength().unwrap(),
                sample.GetUINT32(&MFSampleExtension_CleanPoint).unwrap_or(0) == 1,
            )
        };
        frames.push((time as f64 / 1e7, size, clean));
    }
    let mut small: Vec<u32> = frames.iter().filter(|f| !f.2).map(|f| f.1).collect();
    small.sort_unstable();
    let big = small[small.len() / 2] * 6;
    let mut out: Vec<f64> = Vec::new();
    let mut inside = false;
    for &(time, size, clean) in &frames {
        let is_big = !clean && size > big;
        if is_big && !inside {
            out.push(time);
        }
        inside = is_big;
    }
    out
}

#[test]
fn three_cuts_keep_the_order_the_volume_the_mix_and_the_sync() {
    let folder = folder("cuts");
    let Some(clip) = three_channels(&folder, true) else {
        return;
    };
    let details = clip_details(&clip).unwrap();
    assert!((details.seconds - 12.0).abs() < 0.1, "{}", details.seconds);
    assert_eq!(details.keyframes.len(), 6, "{:?}", details.keyframes);
    assert!(details.has_mix);
    assert_eq!(details.tracks.len(), 3);
    assert_eq!(details.tracks[1].name, "Music");

    let target = folder.join("out.mp4");
    let asked = request(
        &[(0.5, 3.5), (5.2, 7.4), (8.7, 11.5)],
        vec![edit(100, true), edit(50, true), edit(100, true)],
    );
    let kept = run(&clip, &target, &asked);
    // Each part starts at its keyframe, as the page predicts.
    let wanted = [(0.0, 3.5), (4.0, 7.4), (8.0, 11.5)];
    assert_eq!(kept.len(), 3, "{kept:?}");
    for (part, (start, end)) in kept.iter().zip(wanted) {
        assert!(
            (part.start - start).abs() < 0.001 && (part.end - end).abs() < 0.001,
            "{kept:?}"
        );
    }
    assert!(!target.with_extension("mp4.partial").exists());
    assert_eq!(sound_streams(&target), 4, "the mix and three channels");

    // Picture: the flashes land where the cuts put them.
    let found = flashes_in(&target);
    let expected = [1.0, 3.0, 4.5, 6.5, 7.9, 9.9];
    assert_eq!(found.len(), expected.len(), "{found:?}");
    let clicks = decode(&target, 3);
    for (seen, want) in found.iter().zip(expected) {
        assert!((seen - want).abs() < 0.04, "flash at {seen}, wanted {want}");
        // Sound: the click is where the flash is, and the burst's centre is 5 ms into it.
        let off = (click_centre(&clicks, want) - (seen + 0.005)) * 1000.0;
        println!("click {off:.2} ms from its flash at {seen:.3}");
        assert!(
            off.abs() <= 20.0,
            "click is {off:.1} ms off the picture at {want}"
        );
    }

    // Channel tracks are what was captured; the mix has Music at half.
    let (game, music, mix) = (decode(&target, 1), decode(&target, 2), decode(&target, 0));
    assert!((amplitude(&game, 440.0, 1.5, 2.5) / 8_000.0 - 1.0).abs() < 0.1);
    assert!((amplitude(&music, 880.0, 1.5, 2.5) / 8_000.0 - 1.0).abs() < 0.1);
    assert!(
        amplitude(&game, 880.0, 1.5, 2.5) < 200.0,
        "order: track 2 is the game"
    );
    let (low, high) = (
        amplitude(&mix, 440.0, 1.5, 2.5),
        amplitude(&mix, 880.0, 1.5, 2.5),
    );
    assert!(
        (low / 8_000.0 - 1.0).abs() < 0.1 && (high / 4_000.0 - 1.0).abs() < 0.1,
        "{low} {high}"
    );
    // The length of the sound is the length of the picture.
    let length = game.len() as f64 / 96_000.0;
    assert!((length - 10.4).abs() < 0.1, "{length} s of sound");
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn a_muted_channel_is_gone_and_one_out_of_the_mix_has_only_its_own_track() {
    let folder = folder("mute");
    let Some(clip) = three_channels(&folder, false) else {
        return;
    };
    let target = folder.join("out.mp4");
    let mut tracks = vec![edit(100, true), edit(100, false), edit(100, true)];
    tracks[0].muted = true;
    run(&clip, &target, &request(&[(0.0, 6.0)], tracks));
    // The mix, Music and Clicks.
    assert_eq!(sound_streams(&target), 3);
    let (mix, music) = (decode(&target, 0), decode(&target, 1));
    assert!(
        amplitude(&music, 880.0, 1.5, 2.5) > 7_000.0,
        "track 2 is Music now"
    );
    assert!(
        amplitude(&mix, 880.0, 1.5, 2.5) < 200.0,
        "Music is not in the mix"
    );
    assert!(amplitude(&mix, 440.0, 1.5, 2.5) < 200.0, "the Game is gone");
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn a_request_that_changes_no_sound_copies_the_sound_packets() {
    let folder = folder("packets");
    // No info file: the first of the sound tracks is taken for the mix.
    let Some(clip) = three_channels(&folder, false) else {
        return;
    };
    let target = folder.join("out.mp4");
    run(
        &clip,
        &target,
        &request(&[(1.0, 5.0)], vec![edit(100, true); 3]),
    );
    assert_eq!(sound_streams(&target), 4);
    // The first packet of the mix is the very bytes the original holds.
    let first = |path: &Path| {
        let _media = MediaFoundation::start().unwrap();
        let source = Source::open(path).unwrap();
        let stream = source.sound[0];
        source.select(&[stream], true).unwrap();
        let (_, sample) = source.read(stream).unwrap().unwrap();
        // SAFETY: the locked pointer is valid for `length` bytes until Unlock.
        unsafe {
            let buffer = sample.ConvertToContiguousBuffer().unwrap();
            let (mut start, mut length) = (std::ptr::null_mut(), 0);
            buffer.Lock(&mut start, None, Some(&mut length)).unwrap();
            let bytes = std::slice::from_raw_parts(start, length as usize).to_vec();
            buffer.Unlock().unwrap();
            bytes
        }
    };
    assert_eq!(first(&clip), first(&target));
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn cancelling_and_failing_leave_no_file() {
    let folder = folder("cancel");
    let Some(clip) = three_channels(&folder, true) else {
        return;
    };
    let ask = request(&[(0.0, 10.0)], vec![edit(80, true); 3]);
    let target = folder.join("out.mp4");
    let partial = folder.join("out.mp4.partial");
    // Cancelled before it starts.
    let stop = AtomicBool::new(true);
    assert!(export_edit(&clip, &target, &ask, &|_| {}, &stop).is_err());
    // Cancelled once it is under way.
    let stop = AtomicBool::new(false);
    let result = export_edit(
        &clip,
        &target,
        &ask,
        &|_| stop.store(true, Ordering::Relaxed),
        &stop,
    );
    assert_eq!(result.unwrap_err().0, "cancelled");
    assert!(!target.exists() && !partial.exists());
    // A bad request.
    let bad = request(&[(0.0, 99.0)], vec![edit(100, true); 3]);
    assert!(export_edit(&clip, &target, &bad, &|_| {}, &AtomicBool::new(false)).is_err());
    assert!(!target.exists() && !partial.exists());
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn a_preview_is_a_playable_wav_with_peaks_and_can_be_stopped() {
    let folder = folder("preview");
    let Some(clip) = three_channels(&folder, true) else {
        return;
    };
    let out = folder.join("edit");
    let stop = AtomicBool::new(false);
    let full = track_preview(&clip, 1, &edit(100, true), &out, u64::MAX, &stop).unwrap_err();
    assert!(full.0.contains("not enough free space"), "{}", full.0);
    assert_eq!(std::fs::read_dir(&out).unwrap().count(), 0);
    let preview = track_preview(&clip, 1, &edit(100, true), &out, 0, &stop).unwrap();
    let wav = std::fs::read(&preview.file).unwrap();
    assert_eq!(&wav[..4], b"RIFF");
    let data = u32::from_le_bytes(wav[40..44].try_into().unwrap()) as usize;
    assert_eq!(data, wav.len() - 44);
    let seconds = data as f64 / 192_000.0;
    assert!((seconds - 12.0).abs() < 0.1, "{seconds} s");
    assert!(
        preview.peaks.len().abs_diff(240) <= 2,
        "{} peaks",
        preview.peaks.len()
    );
    let pcm: Vec<i16> = wav[44..]
        .chunks_exact(2)
        .map(|b| i16::from_le_bytes([b[0], b[1]]))
        .collect();
    assert!(
        (amplitude(&pcm, 880.0, 2.0, 3.0) / 8_000.0 - 1.0).abs() < 0.1,
        "track 2 is Music"
    );
    // 8000 of 32768 is -12 dBFS, which is 80 on the 0 to 100 scale.
    assert!(
        preview.peaks[100].abs_diff(80) <= 2,
        "{}",
        preview.peaks[100]
    );
    assert!(
        track_preview(&clip, 3, &edit(100, true), &out, 0, &stop).is_err(),
        "no fourth channel"
    );
    stop.store(true, Ordering::Relaxed);
    let before = std::fs::read_dir(&out).unwrap().count();
    assert!(track_preview(&clip, 0, &edit(100, true), &out, 0, &stop).is_err());
    assert_eq!(
        std::fs::read_dir(&out).unwrap().count(),
        before,
        "a stopped preview leaves no file"
    );
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn a_clip_without_a_mix_gets_its_volume_in_the_track_itself() {
    let folder = folder("one-channel");
    let path = folder.join("clip.mp4");
    if !write_clip(&path, SECONDS, &[], &[tone(440.0, 8_000.0)]) {
        return;
    }
    assert_eq!(sound_streams(&path), 1, "one channel has no mix");
    // Half volume is applied to the only track; in_mix means nothing.
    let target = folder.join("half.mp4");
    run(
        &path,
        &target,
        &request(&[(0.0, 6.0)], vec![edit(50, false)]),
    );
    assert_eq!(sound_streams(&target), 1);
    let half = decode(&target, 0);
    assert!(
        (amplitude(&half, 440.0, 1.5, 2.5) / 4_000.0 - 1.0).abs() < 0.1,
        "{}",
        amplitude(&half, 440.0, 1.5, 2.5)
    );
    // Untouched (100, in_mix either way): the sound is copied as it is.
    let target = folder.join("same.mp4");
    run(
        &path,
        &target,
        &request(&[(0.0, 6.0)], vec![edit(100, false)]),
    );
    let same = decode(&target, 0);
    assert!((amplitude(&same, 440.0, 1.5, 2.5) / 8_000.0 - 1.0).abs() < 0.1);
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn mono_puts_a_one_sided_track_in_both_ears_at_its_level() {
    let folder = folder("mono");
    let path = folder.join("clip.mp4");
    let left_only: Vec<i16> = tone(440.0, 8_000.0)
        .chunks_exact(2)
        .flat_map(|p| [p[0], 0])
        .collect();
    if !write_clip(&path, SECONDS, &[], &[left_only]) {
        return;
    }
    let target = folder.join("mono.mp4");
    let mono = TrackEdit {
        mono: true,
        ..edit(100, false)
    };
    run(&path, &target, &request(&[(0.0, 6.0)], vec![mono]));
    let pcm = decode(&target, 0);
    // The right side, read as the left of a copy.
    let right: Vec<i16> = pcm.chunks_exact(2).flat_map(|p| [p[1], p[1]]).collect();
    for side in [&pcm, &right] {
        let level = amplitude(side, 440.0, 1.5, 2.5);
        assert!((level / 8_000.0 - 1.0).abs() < 0.1, "{level}");
    }
    let _ = std::fs::remove_dir_all(&folder);
}

#[test]
fn a_copy_with_every_channel_muted_has_no_sound_track_at_all() {
    let folder = folder("all-muted");
    let Some(clip) = three_channels(&folder, true) else {
        return;
    };
    let target = folder.join("out.mp4");
    let mut tracks = vec![edit(100, true); 3];
    tracks.iter_mut().for_each(|t| t.muted = true);
    run(&clip, &target, &request(&[(0.0, 4.0)], tracks));
    assert_eq!(sound_streams(&target), 0);
    let details = clip_details(&target).unwrap();
    assert!(!details.has_mix && details.tracks.is_empty());
    assert!((details.seconds - 4.0).abs() < 0.1, "{}", details.seconds);
    let _ = std::fs::remove_dir_all(&folder);
}

/// The sound and picture of `clip` copied into a fragmented MP4, as a recording session is.
pub(super) fn fragmented(clip: &Path, target: &Path) {
    let _media = MediaFoundation::start().unwrap();
    let source = Source::open(clip).unwrap();
    let streams: Vec<usize> = std::iter::once(source.video)
        .chain(source.sound.iter().copied())
        .collect();
    source
        .select(&(0..source.types.len()).collect::<Vec<_>>(), true)
        .unwrap();
    let mut samples = Vec::new();
    for (number, &stream) in streams.iter().enumerate() {
        while let Some((time, sample)) = source.read(stream).unwrap() {
            samples.push((time, number as u32, sample));
        }
    }
    samples.sort_by_key(|(time, number, _)| (*time, *number));
    // SAFETY: attributes and writer are set up on this thread before writing begins.
    unsafe {
        let mut attributes = None;
        MFCreateAttributes(&mut attributes, 3).unwrap();
        let attributes = attributes.unwrap();
        attributes
            .SetGUID(
                &MF_TRANSCODE_CONTAINERTYPE,
                &MFTranscodeContainerType_FMPEG4,
            )
            .unwrap();
        attributes
            .SetUINT32(&MF_SINK_WRITER_DISABLE_THROTTLING, 1)
            .unwrap();
        attributes
            .SetUINT64(&MF_MPEG4SINK_MIN_FRAGMENT_DURATION, 10_000_000)
            .unwrap();
        let writer =
            MFCreateSinkWriterFromURL(&windows::core::HSTRING::from(target), None, &attributes)
                .unwrap();
        for &stream in &streams {
            let at = writer.AddStream(&source.types[stream]).unwrap();
            writer
                .SetInputMediaType(at, &source.types[stream], None)
                .unwrap();
        }
        writer.BeginWriting().unwrap();
        let numbers: Vec<u32> = (0..streams.len() as u32).collect();
        let mut settled = 0;
        for (time, number, sample) in samples {
            if time - settled >= 1_000_000 {
                crate::mp4::settle(&writer, &numbers).unwrap();
                settled = time;
            }
            writer.WriteSample(number, &sample).unwrap();
        }
        writer.Finalize().unwrap();
    }
}

#[test]
fn finding_keyframes_by_seeking_gives_what_reading_everything_gives() {
    let folder = folder("details");
    let Some(clip) = three_channels(&folder, true) else {
        return;
    };
    let _media = MediaFoundation::start().unwrap();
    let saved = || {
        let source = Source::open(&clip).unwrap();
        source.select(&[source.video], true).unwrap();
        by_seeking(&source).unwrap()
    };
    // The saved clip is answered by seeking, not by the fallback.
    let (keyframes, end) = saved().expect("a saved clip can be sought");
    assert_eq!(keyframes.len(), 6);
    assert!((end as f64 / 1e7 - 12.0).abs() < 0.1);
    let by_seek = clip_details(&clip).unwrap();
    assert_eq!(by_seek, clip_details_by_scanning(&clip).unwrap());
    assert_eq!(by_seek.keyframes.len(), 6);

    // A session file is fragmented.
    let session = folder.join("session.mp4");
    fragmented(&clip, &session);
    let source = Source::open(&session).unwrap();
    source.select(&[source.video], true).unwrap();
    // Windows seeks a fragmented file to the start of a fragment, so it is read through instead.
    assert!(is_fragmented(&session).unwrap() && !is_fragmented(&clip).unwrap());
    let by_seek = clip_details(&session).unwrap();
    assert_eq!(by_seek, clip_details_by_scanning(&session).unwrap());
    assert!((by_seek.seconds - 12.0).abs() < 0.1, "{by_seek:?}");
    assert_eq!(by_seek.tracks.len(), 3);
    // Only the real keyframes, though Windows also calls a fragment's first picture one.
    assert_eq!(by_seek.keyframes.len(), 6, "{:?}", by_seek.keyframes);
    for real in [0.0, 2.0, 4.0, 6.0, 8.0, 10.0] {
        // Whatever is asked for before the next one, a cut starts there.
        for after in [0.0, 0.5, 1.2, 1.9] {
            let found = source
                .keyframe_before(super::seconds_to_ticks(real + after) + 10)
                .unwrap()
                .unwrap();
            assert!((found as f64 / 1e7 - real).abs() < 0.01, "{real} + {after}");
        }
    }
    // Whatever the reader says of a picture, only the six are marked in a copy.
    source.seek(0).unwrap();
    let mut marked = 0;
    while let Some((_, sample)) = source.read(source.video).unwrap() {
        // SAFETY: the sample was just returned by the reader.
        unsafe { sample.SetUINT32(&MFSampleExtension_CleanPoint, 1) }.unwrap();
        source.mark_keyframe(&sample).unwrap();
        // SAFETY: as above.
        marked += unsafe { sample.GetUINT32(&MFSampleExtension_CleanPoint) }.unwrap();
    }
    assert_eq!(marked, 6);
    for muted in [false, true] {
        // Copied as stored, then with the sound made again: both begin on a keyframe.
        let mut asked = request(&[(3.3, 9.0)], vec![edit(100, true); 3]);
        asked.tracks[0].muted = muted;
        let cut = folder.join(format!("cut-{muted}.mp4"));
        let kept = run(&session, &cut, &asked);
        assert!((kept[0].start - 2.0).abs() < 0.01, "{kept:?}");
        let keys = clip_details(&cut).unwrap().keyframes;
        assert!(keys.len() == 4 && keys[0] < 0.01, "{keys:?}");
        // The file says the same, since players seek by what it says.
        let copy = Source::open(&cut).unwrap();
        copy.select(&[copy.video], true).unwrap();
        let mut said = Vec::new();
        while let Some((time, sample)) = copy.read(copy.video).unwrap() {
            // SAFETY: the sample was just returned by the reader.
            if unsafe { sample.GetUINT32(&MFSampleExtension_CleanPoint) }.unwrap_or(0) == 1 {
                said.push(time as f64 / 1e7);
            }
        }
        assert_eq!(said, keys);
    }
    let _ = std::fs::remove_dir_all(&folder);
}

fn big_ten_minutes() -> PathBuf {
    std::env::temp_dir().join("naddle-v3-edit-ten-minutes-1080p60.mp4")
}

/// A 10 minute 1080p60 clip with real amounts of picture data (about 1 GB), made on the graphics
/// card: `cargo test --release -p naddle-windows --lib make_big_ten_minute_clip -- --ignored`
#[test]
#[ignore = "slow; makes a clip of about a gigabyte in the temp folder"]
fn make_big_ten_minute_clip() {
    assert!(crate::test_clip::write_big_clip(
        &big_ten_minutes(),
        600,
        (1920, 1080),
        60,
        true,
        naddle_core::VideoCodec::H264
    ));
}

/// Time to find the keyframes of the 10 minute clip both ways. Run on its own, after
/// `make_ten_minute_clip`:
/// `cargo test --release -p naddle-windows --lib ten_minute_details -- --ignored --nocapture`
#[test]
#[ignore = "needs the clip from make_ten_minute_clip"]
fn ten_minute_details() {
    for clip in [ten_minutes(), big_ten_minutes()] {
        if !clip.exists() {
            continue;
        }
        for round in 0..3 {
            let started = std::time::Instant::now();
            let by_seek = clip_details(&clip).unwrap();
            let seek = started.elapsed();
            let started = std::time::Instant::now();
            let by_scan = clip_details_by_scanning(&clip).unwrap();
            let scan = started.elapsed();
            assert_eq!(by_seek, by_scan);
            println!(
                "{} ({} MB) round {round}: {} keyframes, seeking {seek:?}, scanning {scan:?}",
                clip.file_name().unwrap().to_string_lossy(),
                std::fs::metadata(&clip).unwrap().len() / 1_000_000,
                by_seek.keyframes.len()
            );
        }
    }
}

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> f32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        (self.0 >> 40) as f32 / (1u64 << 24) as f32 * 2.0 - 1.0
    }
}

/// Voiced bursts four times a second over a little noise.
fn speech() -> Vec<i16> {
    let (mut rng, mut phase) = (Rng(3), 0.0f32);
    (0..SECONDS as usize * 48_000)
        .flat_map(|n| {
            let t = n as f32 / 48_000.0;
            phase += std::f32::consts::TAU
                * (150.0 + 30.0 * (std::f32::consts::TAU * 0.7 * t).sin())
                / 48_000.0;
            let syllable = (t * 4.0).fract();
            let env = if syllable < 0.6 {
                (std::f32::consts::PI * syllable / 0.6).sin().powi(2)
            } else {
                0.0
            };
            let voiced: f32 = (1..=25).map(|k| (phase * k as f32).sin() / k as f32).sum();
            let v = (14_000.0 * env * voiced / 2.0 + 300.0 * rng.next()).clamp(-32768.0, 32767.0)
                as i16;
            [v, v]
        })
        .collect()
}

#[test]
fn clean_voice_quietens_noise_and_keeps_the_sound_where_it_was() {
    let folder = folder("clean");
    let path = folder.join("clip.mp4");
    let mut rng = Rng(9);
    let hiss: Vec<i16> = (0..SECONDS as usize * 96_000)
        .map(|_| (rng.next() * 1_500.0) as i16)
        .collect();
    let voice = speech();
    if !write_clip(&path, SECONDS, &[], &[hiss.clone(), voice.clone()]) {
        return;
    }
    let target = folder.join("out.mp4");
    let mut tracks = vec![edit(100, true); 2];
    tracks[0].clean_voice = true;
    tracks[1].clean_voice = true;
    run(&path, &target, &request(&[(0.0, 8.0)], tracks));
    let (noise, speech_out) = (decode(&target, 1), decode(&target, 2));
    let (from, to) = (4 * 96_000, 8 * 96_000);
    let drop = 20.0 * (rms(&hiss[from..to]) / rms(&noise[from..to]).max(1.0)).log10();
    println!("noise drops {drop:.1} dB");
    assert!(drop >= 8.0, "only {drop:.1} dB");
    // Sound and its cleaned copy line up: the best lag is zero, not the chain's 960 frames.
    let mono = |p: &[i16]| {
        p.chunks_exact(2)
            .map(|s| f64::from(s[0]))
            .collect::<Vec<_>>()
    };
    let (a, b) = (mono(&voice), mono(&speech_out));
    let (from, len) = (48_000, 24_000);
    // A voice repeats every pitch period, so lag 0 need not be the single best; it must be as good
    // as any, and far better than the chain's own 960 frames.
    let at = |lag: usize| (from..from + len).map(|i| a[i] * b[i + lag]).sum::<f64>();
    let best = (0..2400usize).map(at).fold(f64::MIN, f64::max);
    println!(
        "cleaned voice: lag 0 {:.3e}, best {best:.3e}, lag 960 {:.3e}",
        at(0),
        at(960)
    );
    assert!(at(0) > 0.9 * best, "the cleaned voice is not where it was");
    let _ = std::fs::remove_dir_all(&folder);
}

pub(super) fn ten_minutes() -> PathBuf {
    std::env::temp_dir().join("naddle-v3-edit-ten-minutes.mp4")
}

/// Makes the 10 minute clip the speed tests use. Run on its own:
/// `cargo test --release -p naddle-windows --lib make_ten_minute_clip -- --ignored`
#[test]
#[ignore = "slow; makes a 10 minute clip in the temp folder"]
pub(super) fn make_ten_minute_clip() {
    let seconds = 600usize;
    let channels: Vec<Vec<i16>> = [440.0f32, 880.0, 660.0]
        .iter()
        .map(|&hertz| {
            (0..seconds * 48_000)
                .flat_map(|n| {
                    let v = ((n as f32 * hertz * std::f32::consts::TAU / 48_000.0).sin() * 8_000.0)
                        as i16;
                    [v, v]
                })
                .collect()
        })
        .collect();
    assert!(write_clip(&ten_minutes(), seconds as u32, &[], &channels));
}

/// Time and peak memory of one track's preview. Run on its own, after the test above:
/// `cargo test --release -p naddle-windows --lib ten_minute_preview -- --ignored --nocapture`
#[test]
#[ignore = "needs the clip from make_ten_minute_clip"]
fn ten_minute_preview() {
    use windows::Win32::System::ProcessStatus::{GetProcessMemoryInfo, PROCESS_MEMORY_COUNTERS};
    use windows::Win32::System::Threading::GetCurrentProcess;
    let out = folder("speed");
    for clean in [false, true] {
        let started = std::time::Instant::now();
        let preview = track_preview(
            &ten_minutes(),
            1,
            &TrackEdit {
                clean_voice: clean,
                ..edit(100, true)
            },
            &out,
            0,
            &AtomicBool::new(false),
        )
        .unwrap();
        let mut counters = PROCESS_MEMORY_COUNTERS::default();
        // SAFETY: the counters are a valid local of the size passed.
        unsafe {
            GetProcessMemoryInfo(
                GetCurrentProcess(),
                &mut counters,
                std::mem::size_of::<PROCESS_MEMORY_COUNTERS>() as u32,
            )
            .unwrap();
        }
        println!(
            "preview of 10 min, clean voice {clean}: {:.2} s, {} peaks, peak memory so far {:.0} MB",
            started.elapsed().as_secs_f64(),
            preview.peaks.len(),
            counters.PeakWorkingSetSize as f64 / 1e6
        );
    }
    let _ = std::fs::remove_dir_all(&out);
}
