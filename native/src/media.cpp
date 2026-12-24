#include "bitstream.hpp"
#include <ye/avc.hpp>
#include <ye/flac.hpp>
#include <ye/media.hpp>
#include <ye/mp3.hpp>
#include <ye/png.hpp>
namespace ye {
using detail::expect;
void Job::check() const {
  if (cancel && cancel->load(std::memory_order_relaxed))
    throw Cancelled();
}
void Job::report(int64_t current, int64_t total) const {
  check();
  if (progress)
    progress(current, total);
  check();
}
std::span<const CodecInfo> codecs() {
  static constexpr CodecInfo supported[] = {
      {Codec::H264, "H.264", TrackKind::Video, true, true},
      {Codec::Aac, "AAC", TrackKind::Audio, true, true},
      {Codec::Pcm, "PCM", TrackKind::Audio, true, true},
      {Codec::Flac, "FLAC", TrackKind::Audio, true, true},
      {Codec::Mp3, "MP3", TrackKind::Audio, true, true}};
  return supported;
}
const CodecInfo &codecInfo(Codec codec) {
  for (auto &item : codecs())
    if (item.id == codec)
      return item;
  static constexpr CodecInfo unknown{Codec::Unknown, "Unknown",
                                     TrackKind::Other, false, false};
  return unknown;
}
const Stream &MediaHeader::select(TrackKind kind, StreamIndex index) const {
  const Stream *match = nullptr;
  for (auto &stream : streams)
    if (stream.kind == kind && (!index || stream.index == *index)) {
      expect(!match, "several matching tracks, specify a stream index");
      match = &stream;
    }
  expect(match, "no matching media stream");
  return *match;
}
std::vector<std::string> MediaHeader::validate(bool video, bool audio) const {
  std::vector<std::string> issues;
  auto require = [&](TrackKind kind) {
    try {
      auto &stream = select(kind);
      if (!stream.decoderIssue.empty())
        issues.push_back(stream.decoderIssue);
    } catch (const std::invalid_argument &e) {
      issues.push_back(e.what());
    }
  };
  if (video)
    require(TrackKind::Video);
  if (audio)
    require(TrackKind::Audio);
  return issues;
}
namespace {
Rational frameRate(const Mp4Track &track) {
  if (track.samples.empty())
    return {};
  auto step = track.samples.front().duration;
  if (step &&
      std::all_of(track.samples.begin(), track.samples.end(),
                  [&](const auto &sample) { return sample.duration == step; }))
    return {track.timescale, step};
  if (track.duration() <= track.leadIn)
    return {};
  try {
    return {int64_t(track.samples.size()) * track.timescale,
            track.duration() - track.leadIn};
  } catch (const std::overflow_error &) {
    return {};
  }
}
Stream describe(const Mp4Track &track, unsigned index) {
  Stream s;
  s.index = index;
  s.kind = track.kind;
  s.name = track.codec;
  s.start = {track.leadIn, track.timeBase()};
  s.duration = {std::max<int64_t>(0, track.duration() - track.leadIn),
                track.timeBase()};
  s.width = track.width;
  s.height = track.height;
  s.rotation = track.rotation;
  s.color = track.color;
  s.rate = track.rate;
  s.channels = track.channels;
  s.frames = track.samples.size();
  for (auto &entry : track.samples)
    s.bytes += entry.size;
  if (s.kind == TrackKind::Video)
    s.frameRate = frameRate(track);
  try {
    if (s.kind == TrackKind::Video && (s.name == "avc1" || s.name == "avc3")) {
      s.codec = Codec::H264;
      auto c = avc::Config::parse(track.config);
      H264Decoder check(track.config);
      for (auto &seq : c.sequences) {
        auto p = avc::Sps::parse(seq);
        expect(p.chroma == 1 && p.progressive && p.lumaDepth == 8 &&
                   p.chromaDepth == 8 && !p.transformBypass,
               "H264: decoding requires progressive 8-bit 4:2:0");
        if (!s.width)
          s.width = p.width();
        if (!s.height)
          s.height = p.height();
        if (s.color.matrix == 2)
          s.color.matrix = p.color.matrix;
        if (s.color.transfer == 2)
          s.color.transfer = p.color.transfer;
        if (s.color.primaries == 2)
          s.color.primaries = p.color.primaries;
        if (!s.color.range)
          s.color.range = p.color.range;
        if (!s.color.chromaLocation)
          s.color.chromaLocation = p.color.chromaLocation;
      }
    } else if (s.kind == TrackKind::Audio && s.name == "mp4a") {
      s.codec = Codec::Aac;
      auto cfg = AacConfig::parseAsc(track.config);
      AacDecoder check(cfg);
      s.rate = cfg.rate;
      s.channels = cfg.channels;
    } else
      throw std::invalid_argument("unsupported sample entry: " + s.name);
    expect(s.frames && s.duration.ticks > 0, "empty media stream");
  } catch (const std::exception &e) {
    s.decoderIssue = e.what();
  }
  if (s.codec != Codec::Unknown)
    s.name = codecInfo(s.codec).name;
  return s;
}
} // namespace
struct Media::Impl {
  Input input;
  MediaHeader header;
  std::optional<Mp4Movie> movie;
  std::optional<WaveInfo> wave;
  void audio(Codec codec, std::string format, uint32_t rate, uint16_t channels,
             uint64_t frames) {
    header.format = std::move(format);
    expect(rate && rate <= INT32_MAX && channels && frames <= INT64_MAX,
           "invalid audio parameters");
    Stream s;
    s.kind = TrackKind::Audio;
    s.codec = codec;
    s.name = codecInfo(codec).name;
    s.rate = rate;
    s.channels = channels;
    s.start = {0, {1, rate}};
    s.duration = {int64_t(frames), {1, rate}};
    s.bytes = input.bytes().size();
    s.frames = frames;
    header.duration = s.duration;
    header.streams.push_back(std::move(s));
  }
  explicit Impl(Input in) : input(std::move(in)) {
    auto bytes = input.bytes();
    expect(bytes.size() >= 4, "media header too short");
    std::string_view magic(reinterpret_cast<const char *>(bytes.data()), 4);
    if (magic == "RIFF") {
      wave = inspectWave(bytes);
      audio(Codec::Pcm, "wav", wave->rate, wave->channels, wave->frames());
      header.streams[0].bytes = wave->length;
    } else if (magic == "fLaC") {
      auto f = inspectFlac(bytes);
      audio(Codec::Flac, "flac", f.rate, f.channels, f.totalFrames);
    } else if (magic.starts_with("ID3") || bytes[0] == 255 ||
               (bytes[0] == 0x56 && (bytes[1] & 0xe0) == 0xe0)) {
      auto adts = [&] {
        auto a = inspectAac(bytes);
        audio(Codec::Aac, "aac", a.config.rate, a.config.channels,
              a.packets * 1024);
      };
      if (bytes[0] == 0x56 || (bytes[0] == 255 && (bytes[1] & 0xf6) == 0xf0))
        adts();
      else {
        try {
          auto m = inspectMp3(bytes);
          audio(Codec::Mp3, "mp3", m.rate, m.channels, m.frames);
        } catch (const std::invalid_argument &) {
          if (!magic.starts_with("ID3"))
            throw;
          adts();
        }
      }
    } else {
      movie = inspectMp4(bytes);
      header.format = movie->quickTime    ? "mov"
                      : movie->fragmented ? "fmp4"
                                          : "mp4";
      for (auto &t : movie->tracks) {
        auto &s = header.streams.emplace_back(
            describe(t, unsigned(header.streams.size())));
        if (s.end() > header.duration)
          header.duration = s.end();
      }
    }
  }
};
Media::Media(Input in) : impl(std::make_shared<Impl>(std::move(in))) {}
ByteView Media::bytes() const { return impl->input.bytes(); }
const MediaHeader &Media::header() const { return impl->header; }
const Mp4Movie *Media::movie() const {
  return impl->movie ? &*impl->movie : nullptr;
}
const WaveInfo *Media::wave() const {
  return impl->wave ? &*impl->wave : nullptr;
}
} // namespace ye
