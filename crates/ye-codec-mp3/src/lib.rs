//! 单声道或双声道 MP3 文件与交织 f32 样本互转。
use std::io::{self, ErrorKind, Write};

use rusty_mp3::header::FrameHeader;
use rusty_mp3::{Mp3Decode, Mp3Encoder, Mp3EncoderConfig};

/// Samples alternate between channels, in playback order.
#[derive(Debug)]
pub struct DecodedAudio {
    pub sample_rate: u32,
    pub channels: u16,
    pub samples: Vec<f32>,
}

fn invalid(message: &'static str) -> io::Error {
    io::Error::new(ErrorKind::InvalidData, message)
}

fn codec_error(error: rusty_mp3::Error) -> io::Error {
    io::Error::new(ErrorKind::InvalidData, error)
}

/// Remove file-level tags before walking the Layer III frames. Sizes from
/// tags are used only for checked slicing, never for allocations.
fn audio_bytes(mut bytes: &[u8]) -> io::Result<&[u8]> {
    while bytes.starts_with(b"ID3") {
        let tag = bytes
            .get(..10)
            .ok_or_else(|| invalid("truncated ID3 header"))?;
        if !(2..=4).contains(&tag[3]) || tag[6..10].iter().any(|n| n & 0x80 != 0) {
            return Err(invalid("invalid ID3v2 tag"));
        }
        let size = tag[6..10]
            .iter()
            .fold(0usize, |n, b| (n << 7) | usize::from(*b));
        let footer = tag[3] == 4 && tag[5] & 0x10 != 0;
        bytes = bytes
            .get(10 + size + 10 * usize::from(footer)..)
            .ok_or_else(|| invalid("truncated ID3v2 tag"))?;
    }
    if bytes.len() >= 128 && bytes[bytes.len() - 128..].starts_with(b"TAG") {
        bytes = &bytes[..bytes.len() - 128];
    }
    if let Some(footer) = bytes
        .last_chunk::<32>()
        .filter(|f| f.starts_with(b"APETAGEX"))
    {
        let size = u32::from_le_bytes(footer[12..16].try_into().unwrap()) as usize;
        if !(32..=bytes.len()).contains(&size) {
            return Err(invalid("invalid APE tag size"));
        }
        bytes = &bytes[..bytes.len() - size];
        if bytes
            .last_chunk::<32>()
            .is_some_and(|tag| tag.starts_with(b"APETAGEX"))
        {
            bytes = &bytes[..bytes.len() - 32];
        }
    }
    Ok(bytes)
}

/// FFmpeg-compatible Xing/Info trimming. The tag itself is a metadata frame.
/// A recognized encoder extension additionally gives a 12-bit encoder delay
/// and a 12-bit end padding. Decoding shifts the signal by 529 samples.
#[derive(Default)]
struct Xing {
    frames: Option<usize>,
    trim: Option<(usize, usize)>,
}

fn xing_info(data: &[u8]) -> io::Result<Option<Xing>> {
    if !matches!(data.get(..4), Some(b"Xing" | b"Info")) {
        return Ok(None);
    }
    let flags = u32::from_be_bytes(
        *data
            .get(4..)
            .and_then(|b| b.first_chunk())
            .ok_or_else(|| invalid("truncated Xing flags"))?,
    );
    let mut fields = &data[8..];
    let mut tag = Xing::default();
    for (flag, size) in [(1, 4), (2, 4), (4, 100), (8, 4)] {
        if flags & flag != 0 {
            let (field, rest) = fields
                .split_at_checked(size)
                .ok_or_else(|| invalid("truncated Xing field"))?;
            if flag == 1 {
                tag.frames = Some(u32::from_be_bytes(field.try_into().unwrap()) as usize);
            }
            fields = rest;
        }
    }
    if fields.starts_with(b"LAME") || fields.starts_with(b"Lavc") || fields.starts_with(b"Lavf") {
        let dp = fields
            .get(21..24)
            .ok_or_else(|| invalid("truncated gapless metadata"))?;
        let delay = (usize::from(dp[0]) << 4) | usize::from(dp[1] >> 4);
        let padding = (usize::from(dp[1] & 15) << 8) | usize::from(dp[2]);
        if delay != 0 || padding != 0 {
            tag.trim = Some((delay + 529, padding.saturating_sub(529)));
        }
    }
    Ok(Some(tag))
}

/// Decode a complete MPEG-1/2/2.5 Layer III file. A lossy stream lacking a
/// gapless tag retains its full decoded length. Corrupt or truncated frames
/// are reported so an editor cannot silently save a shortened recording.
pub fn decode(bytes: &[u8]) -> io::Result<DecodedAudio> {
    let mut bytes = audio_bytes(bytes)?;
    let mut decoder = Mp3Decode::new();
    let mut output = DecodedAudio {
        sample_rate: 0,
        channels: 0,
        samples: Vec::new(),
    };
    let mut tag = None;
    let mut frame_count = 0;
    while !bytes.is_empty() {
        if bytes[0] == 0 && bytes.iter().all(|&b| b == 0) {
            break;
        }
        let header = FrameHeader::parse(
            *bytes
                .first_chunk()
                .ok_or_else(|| invalid("truncated MP3 header"))?,
        )
        .map_err(codec_error)?;
        let (frame, rest) = bytes
            .split_at_checked(header.frame_size())
            .ok_or_else(|| invalid("truncated MP3 frame"))?;
        bytes = rest;
        let side_start = 4 + 2 * usize::from(header.crc_protected);
        let side_end = side_start + header.side_info_len();
        let (prefix, main) = frame
            .split_at_checked(side_end)
            .ok_or_else(|| invalid("MP3 side information exceeds frame"))?;
        let channels = header.channel_mode.channels() as u16;
        if output.sample_rate == 0 {
            output.sample_rate = header.sample_rate;
            output.channels = channels;
            // Xing encoders conventionally use the offset without CRC even on
            // protected streams. Others place the tag immediately after CRC + side info.
            tag = xing_info(&frame[4 + header.side_info_len()..])?;
            if tag.is_none() && header.crc_protected {
                tag = xing_info(main)?;
            }
            if tag.is_some() {
                continue;
            }
        }
        if (header.sample_rate, channels) != (output.sample_rate, output.channels) {
            return Err(invalid("sample rate or channel count changed within MP3"));
        }
        output.samples.extend(
            decoder
                .decode_frame(&header, &prefix[side_start..], main)
                .map_err(codec_error)?,
        );
        frame_count += 1;
    }
    if frame_count == 0 {
        return Err(invalid("no MP3 audio frames"));
    }
    if let Some(tag) = tag {
        if tag.frames.is_some_and(|n| n != 0 && n != frame_count) {
            return Err(invalid("Xing frame count does not match audio"));
        }
        if let Some((start, end)) = tag.trim {
            let channels = usize::from(output.channels);
            if start + end > output.samples.len() / channels {
                return Err(invalid("invalid MP3 gapless sample range"));
            }
            let end = output.samples.len() - end * channels;
            output.samples.copy_within(start * channels..end, 0);
            output.samples.truncate(end - start * channels);
        }
    }
    Ok(output)
}

/// Encode interleaved mono/stereo PCM at an exact MPEG Layer III CBR bitrate.
/// The leading Info tag records the sample count, delay and end padding.
pub fn encode(
    mut writer: impl Write,
    samples: &[f32],
    sample_rate: u32,
    channels: u16,
    bitrate_kbps: u32,
) -> io::Result<()> {
    if !matches!(channels, 1 | 2)
        || samples.is_empty()
        || !samples.len().is_multiple_of(usize::from(channels))
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "expected complete mono or stereo PCM frames",
        ));
    }
    let header = rusty_mp3::encoder_header(sample_rate, channels, bitrate_kbps)
        .map_err(|e| io::Error::new(ErrorKind::InvalidInput, e))?;
    if header.bitrate_kbps != bitrate_kbps {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "unsupported MP3 bitrate at this sample rate",
        ));
    }
    if samples.iter().any(|s| !s.is_finite()) {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "non-finite PCM sample",
        ));
    }
    let mut encoder = Mp3Encoder::new(Mp3EncoderConfig {
        bitrate_kbps,
        vbr_quality: None,
    });
    encoder
        .push_pcm_f32(samples, channels, sample_rate)
        .map_err(codec_error)?;
    // Delay output until the encoder can fill the leading tag with final counts.
    // This also supports non-seekable writers.
    encoder.finish();
    loop {
        match encoder.next_packet() {
            Ok(packet) => writer.write_all(&packet)?,
            Err(rusty_mp3::Error::Eof) => return Ok(()),
            Err(e) => return Err(codec_error(e)),
        }
    }
}
