use std::{fs, io::ErrorKind, path::Path, process::Command};
use ye_codec_mp3::{decode, encode};

fn tones(rate: u32, channels: u16, frames: usize) -> Vec<f32> {
    (0..frames)
        .flat_map(|i| {
            (0..channels).map(move |ch| {
                let t = i as f32 / rate as f32 * std::f32::consts::TAU;
                let f = 317.0 + f32::from(ch) * 431.0;
                0.26 * (t * f).sin() + 0.08 * (t * f * 2.7).sin()
            })
        })
        .collect()
}

fn snr(reference: &[f32], actual: &[f32]) -> f64 {
    assert_eq!(reference.len(), actual.len());
    let energy: f64 = reference.iter().map(|&s| f64::from(s).powi(2)).sum();
    let error: f64 = reference
        .iter()
        .zip(actual)
        .map(|(&x, &y)| f64::from(x - y).powi(2))
        .sum();
    10.0 * (energy / error).log10()
}

#[test]
fn tags_and_codec_delay_do_not_extend_a_clip() {
    for (rate, channels, bitrate, frames) in [
        (44100, 2, 192, 10317),
        (22050, 1, 64, 3099),
        (8000, 1, 32, 73),
    ] {
        let pcm = tones(rate, channels, frames);
        let mut bytes = b"ID3\x04\x00\x00\x00\x00\x00\x03abc".to_vec();
        encode(&mut bytes, &pcm, rate, channels, bitrate).unwrap();
        let mut id3v1 = [0; 128];
        id3v1[..3].copy_from_slice(b"TAG");
        bytes.extend(id3v1);
        let read = decode(&bytes).unwrap();
        assert_eq!((read.sample_rate, read.channels), (rate, channels));
        assert!(snr(&pcm, &read.samples) > 12.0);
        bytes.truncate(bytes.len() - 129);
        assert!(decode(&bytes).is_err());
    }
}

#[test]
fn rejects_invalid_settings_and_damaged_files() {
    for (samples, rate, ch, bitrate) in [
        (&[][..], 44100, 1, 128),
        (&[0.0], 44100, 2, 128),
        (&[0.0], 96000, 1, 128),
        (&[0.0], 22050, 1, 320),
        (&[f32::NAN], 48000, 1, 128),
    ] {
        assert_eq!(
            encode(Vec::new(), samples, rate, ch, bitrate)
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
    }
    for bytes in [
        &b""[..],
        &b"ID3\x04\x00\x00\x7f\x7f\x7f\x7f"[..],
        &b"RIFF\0\0\0\0WAVE"[..],
    ] {
        assert_eq!(decode(bytes).unwrap_err().kind(), ErrorKind::InvalidData);
    }
}

fn ffmpeg(dir: &Path, args: &[&str]) -> Vec<u8> {
    let out = Command::new("ffmpeg")
        .args(["-nostdin", "-loglevel", "error", "-y"])
        .args(args)
        .current_dir(dir)
        .output()
        .unwrap();
    assert!(
        out.status.success(),
        "{}",
        String::from_utf8_lossy(&out.stderr)
    );
    out.stdout
}

fn ffmpeg_decode(dir: &Path, file: &str) -> Vec<f32> {
    ffmpeg(dir, &["-i", file, "-f", "f32le", "-c:a", "pcm_f32le", "-"])
        .chunks_exact(4)
        .map(|b| f32::from_le_bytes(b.try_into().unwrap()))
        .collect()
}

fn check_external(dir: &Path, pcm: &[f32], rate: u32, ch: u16, kbps: u32, vbr: bool) {
    encode(
        fs::File::create(dir.join("ye.mp3")).unwrap(),
        pcm,
        rate,
        ch,
        kbps,
    )
    .unwrap();
    let external = ffmpeg_decode(dir, "ye.mp3");
    let quality = snr(pcm, &external);
    fs::write(
        dir.join("source.pcm"),
        pcm.iter().flat_map(|s| s.to_le_bytes()).collect::<Vec<_>>(),
    )
    .unwrap();
    let bitrate = format!("{kbps}k");
    let (mode, value) = if vbr {
        ("-q:a", "2")
    } else {
        ("-b:a", bitrate.as_str())
    };
    ffmpeg(
        dir,
        &[
            "-f",
            "f32le",
            "-ar",
            &rate.to_string(),
            "-ac",
            &ch.to_string(),
            "-i",
            "source.pcm",
            "-c:a",
            "libmp3lame",
            mode,
            value,
            "reference.mp3",
        ],
    );
    let external = ffmpeg_decode(dir, "reference.mp3");
    let read = decode(&fs::read(dir.join("reference.mp3")).unwrap()).unwrap();
    assert_eq!((read.sample_rate, read.channels), (rate, ch));
    let channels = usize::from(ch);
    let reference_frames = external.len() / channels;
    let source_frames = pcm.len() / channels;
    // The external encoder can round its signaled duration at the last MPEG frame.
    // Both decoders must agree exactly on the resulting file's length.
    assert!(
        reference_frames.abs_diff(source_frames) <= if rate >= 32000 { 1152 } else { 576 },
        "reference encoder duration: {source_frames} → {reference_frames} samples/channel"
    );
    let agreement = snr(&external, &read.samples);
    eprintln!(
        "{rate} Hz × {ch} @ {kbps} kb/s, {source_frames} source samples/channel, {reference_frames} libmp3lame samples/channel; Ye → FFmpeg SNR {quality:.2} dB, FFmpeg → Ye decoder agreement {agreement:.2} dB"
    );
    assert!(quality > 18.0, "Ye to FFmpeg SNR {quality}");
    assert!(agreement > 75.0, "FFmpeg to Ye agreement {agreement}");
}

#[test]
#[ignore = "需要 FFmpeg 及 libmp3lame 作独立对拍"]
fn ffmpeg_interoperability() {
    let dir =
        Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("mp3-oracle-{}", std::process::id()));
    fs::create_dir_all(&dir).unwrap();
    for (rate, ch, bitrate) in [(44100, 2, 192), (48000, 1, 128), (22050, 1, 64)] {
        check_external(
            &dir,
            &tones(rate, ch, rate as usize / 2 + 117),
            rate,
            ch,
            bitrate,
            true,
        );
    }
    fs::remove_dir_all(dir).unwrap();
}

#[test]
#[ignore = "需要 FFmpeg 和 libmp3lame，并通过 YE_SPEECH_FIXTURE 提供语音或使用 macOS Samantha"]
fn ffmpeg_speech_interoperability() {
    let dir =
        Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("mp3-speech-{}", std::process::id()));
    fs::create_dir_all(&dir).unwrap();
    let input = match std::env::var_os("YE_SPEECH_FIXTURE") {
        Some(fixture) => {
            fs::copy(fixture, dir.join("speech.input")).expect("读取语音样本");
            "speech.input"
        }
        #[cfg(target_os = "macos")]
        None => {
            let voice = Command::new("say")
            .current_dir(&dir)
            .args([
                "-v", "Samantha", "-r", "174", "-o", "speech.aiff",
                "Along the seawall, twelve fishing boats passed slowly. At sunrise, the tide began to rise.",
            ])
            .output()
            .unwrap();
            assert!(
                voice.status.success(),
                "{}",
                String::from_utf8_lossy(&voice.stderr)
            );
            "speech.aiff"
        }
        #[cfg(not(target_os = "macos"))]
        None => panic!("请通过 YE_SPEECH_FIXTURE 指定语音样本"),
    };
    for (rate, ch, bitrate) in [
        (16000, 1, 48),
        (32000, 1, 96),
        (44100, 2, 128),
        (48000, 2, 192),
        (48000, 2, 320),
    ] {
        let bytes = ffmpeg(
            &dir,
            &[
                "-i",
                input,
                "-ar",
                &rate.to_string(),
                "-ac",
                "1",
                "-f",
                "f32le",
                "-",
            ],
        );
        let mono: Vec<_> = bytes
            .chunks_exact(4)
            .map(|b| f32::from_le_bytes(b.try_into().unwrap()))
            .collect();
        assert!(mono.len() > rate as usize);
        // A quieter, delayed right channel detects channel swaps and silent collapse to mono.
        let pcm = if ch == 2 {
            mono.iter()
                .enumerate()
                .flat_map(|(i, &s)| [s, i.checked_sub(71).map_or(0.0, |j| mono[j] * 0.39)])
                .collect()
        } else {
            mono
        };
        check_external(&dir, &pcm, rate, ch, bitrate, false);
    }
    fs::remove_dir_all(dir).unwrap();
}
