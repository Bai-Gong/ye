use std::{fs, path::PathBuf, process::Command, sync::atomic::AtomicBool};
struct Temp(PathBuf);
impl Temp {
    fn new() -> Self {
        let p = std::env::temp_dir().join(format!(
            "ye-cli-wav-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        fs::create_dir(&p).unwrap();
        Self(p)
    }
}
impl Drop for Temp {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn fixture() -> Vec<u8> {
    let mut b = b"RIFF".to_vec();
    b.extend(9636u32.to_le_bytes());
    b.extend(b"WAVEfmt ");
    b.extend(16u32.to_le_bytes());
    b.extend(1u16.to_le_bytes());
    b.extend(1u16.to_le_bytes());
    b.extend(48000u32.to_le_bytes());
    b.extend(96000u32.to_le_bytes());
    b.extend(2u16.to_le_bytes());
    b.extend(16u16.to_le_bytes());
    b.extend(b"data");
    b.extend(9600u32.to_le_bytes());
    for i in 0..4800 {
        b.extend(((i % 100) * 200 - 10000i16).to_le_bytes());
    }
    b
}
#[test]
fn cli_probes_and_exports_wav_and_converts_pcm_to_aac() {
    let dir = Temp::new();
    let input = dir.0.join("source.wav");
    let wav = dir.0.join("float.wav");
    let mp4 = dir.0.join("audio.mp4");
    fs::write(&input, fixture()).unwrap();
    let report = ye_cli::probe(&input).unwrap();
    assert!(report.contains(": wav,"));
    assert!(report.contains("codec=pcm"));
    let output = Command::new(env!("CARGO_BIN_EXE_ye"))
        .env("PATH", "")
        .arg("export-wav")
        .arg(&input)
        .arg(&wav)
        .args(["--format", "f32", "--stream", "0"])
        .output()
        .unwrap();
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
    let h = ye::media::inspect(Box::new(fs::File::open(&wav).unwrap())).unwrap();
    assert_eq!(h.streams[0].nb_frames, Some(4800));
    let options = ye_cli::ConvertOptions {
        audio: ye_cli::ConvertAudio::Aac { kbps: 128 },
        no_video: true,
        ..Default::default()
    };
    ye_cli::convert(&input, &mp4, &options, &|_, _| {}, &AtomicBool::new(false)).unwrap();
    let h = ye::media::inspect(Box::new(fs::File::open(&mp4).unwrap())).unwrap();
    assert_eq!(h.streams.len(), 1);
    assert_eq!(h.streams[0].codec.codec, ye::codec::CodecId::Aac);
    assert!((h.duration.unwrap().to_seconds() - 0.1).abs() < 0.000001);
    let original = fs::read(&mp4).unwrap();
    assert!(ye_cli::convert(&input, &mp4, &options, &|_, _| {}, &AtomicBool::new(false)).is_err());
    assert_eq!(fs::read(&mp4).unwrap(), original);
    assert!(ye_cli::remux(&input, &mp4).is_err());
    assert_eq!(fs::read(&mp4).unwrap(), original);
    let cancelled = dir.0.join("cancelled.mp4");
    assert!(
        ye_cli::convert(
            &input,
            &cancelled,
            &options,
            &|_, _| {},
            &AtomicBool::new(true)
        )
        .is_err()
    );
    assert!(!cancelled.exists());
    let badcopy = dir.0.join("bad-copy.mp4");
    assert!(
        ye_cli::convert(
            &input,
            &badcopy,
            &ye_cli::ConvertOptions {
                no_video: true,
                ..Default::default()
            },
            &|_, _| {},
            &AtomicBool::new(false)
        )
        .is_err()
    );
    assert!(!badcopy.exists());
    assert_eq!(fs::read_dir(&dir.0).unwrap().count(), 3);
}
#[test]
fn wav_cli_rejects_ambiguous_or_malformed_arguments() {
    let parse =
        |args: &[&str]| ye_cli::parse_args(&args.iter().map(|s| (*s).into()).collect::<Vec<_>>());
    for args in [
        vec!["export-wav", "in", "out", "--format", "mp3"],
        vec!["export-wav", "in", "out", "--stream", "-1"],
        vec![
            "export-wav",
            "in",
            "out",
            "--format",
            "s16",
            "--format",
            "f32",
        ],
        vec!["export-wav", "in", "out", "--stream", "0", "--stream", "1"],
        vec!["export-wav", "in"],
    ] {
        assert!(parse(&args).is_err());
    }
    assert!(matches!(
        parse(&["export-wav", "in", "out"]),
        Ok(ye_cli::Command::ExportWav { .. })
    ));
}

#[test]
#[ignore = "需要 FFmpeg，并通过 YE_SPEECH_FIXTURE 提供语音或使用 macOS Samantha"]
fn spoken_audio_matches_reference_across_wav_and_m4a() {
    let dir = Temp::new();
    let run = |app: &str, args: &[&str]| {
        let output = Command::new(app)
            .args(args)
            .current_dir(&dir.0)
            .output()
            .unwrap();
        assert!(
            output.status.success(),
            "{app}: {}",
            String::from_utf8_lossy(&output.stderr)
        );
        output.stdout
    };
    let ffmpeg = |args: &[&str]| {
        let mut argv = vec!["-nostdin", "-v", "error", "-y"];
        argv.extend_from_slice(args);
        run("ffmpeg", &argv)
    };
    let input = match std::env::var_os("YE_SPEECH_FIXTURE") {
        Some(fixture) => {
            fs::copy(fixture, dir.0.join("speech.input")).expect("读取语音样本");
            "speech.input"
        }
        #[cfg(target_os = "macos")]
        None => {
            run(
                "say",
                &[
                    "-v",
                    "Samantha",
                    "-r",
                    "174",
                    "-o",
                    "speech.aiff",
                    "Along the seawall, twelve fishing boats passed slowly. At sunrise, the tide began to rise.",
                ],
            );
            "speech.aiff"
        }
        #[cfg(not(target_os = "macos"))]
        None => panic!("请通过 YE_SPEECH_FIXTURE 指定语音样本"),
    };
    ffmpeg(&[
        "-i",
        input,
        "-ac",
        "1",
        "-ar",
        "48000",
        "-c:a",
        "pcm_s16le",
        "source.wav",
    ]);
    ffmpeg(&[
        "-i",
        "source.wav",
        "-c:a",
        "aac",
        "-b:a",
        "128k",
        "reference.m4a",
    ]);
    let cli = env!("CARGO_BIN_EXE_ye");
    run(
        cli,
        &["export-wav", "source.wav", "copy.wav", "--format", "s16"],
    );
    run(
        cli,
        &[
            "convert",
            "source.wav",
            "encoded.m4a",
            "--no-video",
            "--audio",
            "aac:128",
        ],
    );
    run(
        cli,
        &[
            "export-wav",
            "reference.m4a",
            "decoded.wav",
            "--format",
            "f32",
        ],
    );
    let pcm = |file| {
        ffmpeg(&["-i", file, "-f", "f32le", "-"])
            .chunks_exact(4)
            .map(|b| f32::from_le_bytes(b.try_into().unwrap()))
            .collect::<Vec<_>>()
    };
    let source = pcm("source.wav");
    assert!(source.len() > 48000);
    assert_eq!(source, pcm("copy.wav"));
    let compare = |a: &[f32], b: &[f32]| {
        assert_eq!(a.len(), b.len());
        let energy: f64 = a.iter().map(|&n| f64::from(n).powi(2)).sum();
        let error: f64 = a
            .iter()
            .zip(b)
            .map(|(&x, &y)| f64::from(x - y).powi(2))
            .sum();
        10.0 * (energy / error).log10()
    };
    let encode = compare(&source, &pcm("encoded.m4a"));
    let reference = pcm("reference.m4a");
    assert_eq!(reference.len(), source.len());
    let decode = compare(&reference, &pcm("decoded.wav"));
    eprintln!(
        "{} mono samples at 48 kHz; PCM exact, AAC encode SNR {encode:.2} dB, AAC decoder agreement {decode:.2} dB",
        source.len()
    );
    assert!(encode > 20.0 && decode > 50.0);
}
