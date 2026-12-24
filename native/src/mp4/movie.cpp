#include "detail.hpp"
namespace ye {
using namespace mp4;
Mp4Format Mp4Format::aac(AacConfig config) {
  Mp4Format t;
  t.kind = TrackKind::Audio;
  t.codec = "mp4a";
  t.timescale = t.rate = config.rate;
  t.channels = config.channels;
  t.config = config.asc();
  return t;
}
Mp4Format Mp4Format::avc(uint16_t width, uint16_t height, uint32_t timescale,
                         Bytes avcc) {
  Mp4Format t;
  t.kind = TrackKind::Video;
  t.codec = "avc1";
  t.width = width;
  t.height = height;
  t.timescale = timescale;
  t.config = std::move(avcc);
  return t;
}
ByteView Mp4Sample::bytes(ByteView file) const {
  expect(offset <= file.size() && size <= file.size() - offset,
         "MP4 sample out of bounds");
  return file.subspan(offset, size);
}
int64_t Mp4Track::mediaDuration() const {
  return samples.empty() ? 0 : add(samples.back().dts, samples.back().duration);
}
int64_t Mp4Track::duration() const {
  expect(mediaStart >= 0 && leadIn >= 0 && presentationDuration >= 0,
         "invalid MP4 presentation");
  if (presentationDuration)
    return presentationDuration;
  return add(leadIn, std::max<int64_t>(0, add(mediaDuration(), -mediaStart)));
}
int64_t Mp4Track::presentationTime(size_t sample) const {
  expect(mediaStart >= 0 && leadIn >= 0, "invalid MP4 edit");
  return add(add(samples.at(sample).pts, -mediaStart), leadIn);
}
size_t Mp4Track::keyframeBefore(Timestamp position) const {
  auto time = position.rescale(timeBase(), Rounding::Down).ticks;
  auto best = SIZE_MAX;
  for (size_t i = 0; i < samples.size(); i++)
    if (samples[i].keyframe) {
      auto stamp = presentationTime(i);
      if (best == SIZE_MAX ||
          (stamp <= time &&
           (presentationTime(best) > time || stamp > presentationTime(best))))
        best = i;
    }
  expect(best != SIZE_MAX, "no MP4 sync sample");
  return best;
}
Packet Mp4Track::packet(ByteView file, uint32_t stream, size_t sample) const {
  const auto &s = samples.at(sample);
  auto bytes = s.bytes(file);
  return {stream,
          Timestamp{s.pts, timeBase()},
          Timestamp{s.dts, timeBase()},
          Timestamp{s.duration, timeBase()},
          s.keyframe,
          Bytes(bytes.begin(), bytes.end())};
}
const Mp4Track *Mp4Movie::first(TrackKind kind) const {
  for (auto &t : tracks)
    if (t.kind == kind)
      return &t;
  return nullptr;
}
void remuxMp4(ByteView file, ByteSink sink, Mp4Layout mode) {
  auto m = inspectMp4(file);
  std::vector<Mp4Format> formats;
  std::vector<size_t> next(m.tracks.size());
  for (auto &t : m.tracks)
    formats.push_back(t);
  Mp4Writer w(std::move(sink), std::move(formats), mode);
  while (true) {
    size_t best = SIZE_MAX;
    Timestamp time{};
    for (size_t i = 0; i < m.tracks.size(); i++) {
      auto &t = m.tracks[i];
      if (next[i] == t.samples.size())
        continue;
      Timestamp candidate{t.samples[next[i]].dts, t.timeBase()};
      if (best == SIZE_MAX || candidate < time) {
        best = i;
        time = candidate;
      }
    }
    if (best == SIZE_MAX)
      break;
    auto &s = m.tracks[best].samples[next[best]++];
    w.write(best, s.bytes(file), s.dts, s.pts, s.duration, s.keyframe);
  }
  w.finish();
}
Audio decodeMp4Audio(ByteView file, size_t limit) {
  auto movie = inspectMp4(file);
  auto t = movie.first(TrackKind::Audio);
  expect(t, "MP4 contains no audio");
  return decodeMp4Audio(file, *t, limit);
}
Audio decodeMp4Audio(ByteView file, const Mp4Track &t, size_t limit) {
  expect(t.kind == TrackKind::Audio && t.codec == "mp4a" && !t.samples.empty(),
         "no AAC track");
  auto config = AacConfig::parseAsc(t.config);
  AacDecoder decoder(config);
  int64_t frames = rescale(t.duration(), t.timescale, config.rate);
  expect(frames > 0 && uint64_t(frames) <= limit / config.channels,
         "invalid MP4 audio length or sample limit exceeded");
  Audio out{config.rate, config.channels,
            std::vector<float>(size_t(frames) * config.channels)};
  // Decode AAC priming for overlap but never copy it into an empty edit.
  int64_t previous = rescale(t.leadIn, t.timescale, config.rate);
  for (size_t i = 0; i < t.samples.size(); i++) {
    auto &s = t.samples[i];
    auto start = rescale(t.presentationTime(i), t.timescale, config.rate);
    if (start >= frames)
      break;
    auto decoded = decoder.decode(s.bytes(file));
    int64_t end = std::min(
        frames,
        add(start, std::min<int64_t>(
                       1024, rescale(s.duration, t.timescale, config.rate))));
    auto first = std::max(previous, start);
    if (end > first) {
      size_t offset = size_t(first - start) * config.channels;
      std::copy_n(decoded.samples.data() + offset,
                  size_t(end - first) * config.channels,
                  out.samples.data() + size_t(first) * config.channels);
      previous = end;
    }
  }
  return out;
}
Bytes encodeM4a(const Audio &a, unsigned kbps, Mp4Layout mode) {
  auto frames = a.frames();
  expect(frames > 0 && frames <= INT64_MAX, "invalid M4A input length");
  AacConfig config{a.rate, a.channels};
  auto track = Mp4Format::aac(config);
  track.mediaStart = AacEncoder::delay;
  track.presentationDuration = int64_t(frames);
  Bytes out;
  Mp4Writer w([&](ByteView p) { out.insert(out.end(), p.begin(), p.end()); },
              {track}, mode);
  AacEncoder encoder(config, kbps);
  std::span<const float> input = a.samples;
  int64_t time = 0;
  while (true) {
    auto block =
        input.first(std::min(input.size(), size_t(1024) * config.channels));
    auto packet = encoder.encode(block);
    auto duration = uint32_t(std::min<int64_t>(
        1024, add(int64_t(frames), AacEncoder::delay) - time));
    w.write(0, packet, time, time, duration, true);
    if (block.empty())
      break;
    input = input.subspan(block.size());
    time += 1024;
  }
  w.finish();
  return out;
}
} // namespace ye
