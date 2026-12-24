#include "bitstream.hpp"
#include <cmath>
#include <ye/flac.hpp>
#include <ye/media.hpp>
#include <ye/mp3.hpp>
namespace ye {
using detail::expect;
struct AudioReader::Impl {
  Media source;
  const Stream &info;
  int64_t cursor = 0, length = 0;
  const Mp4Track *track = nullptr;
  std::optional<AacDecoder> decoder;
  size_t next = 0;
  int64_t from = 0, to = 0;
  Audio buffered{};
  Impl(Media input, StreamIndex index)
      : source(std::move(input)),
        info(source.header().select(TrackKind::Audio, index)) {
    if (!info.decoderIssue.empty())
      throw std::invalid_argument(info.decoderIssue);
    expect(info.rate && info.channels, "invalid audio stream");
    length = info.end().rescale({1, info.rate}).ticks;
    if (source.movie()) {
      track = &source.movie()->tracks.at(info.index);
      for (size_t i = 1; i < track->samples.size(); i++)
        expect(track->samples[i - 1].pts <= track->samples[i].pts,
               "nonmonotonic AAC packet times");
      seek(0);
    } else if (!source.wave()) {
      switch (info.codec) {
      case Codec::Aac:
        buffered = decodeAac(source.bytes());
        break;
      case Codec::Mp3:
        buffered = decodeMp3(source.bytes());
        break;
      case Codec::Flac:
        buffered = decodeFlac(source.bytes());
        break;
      default:
        throw std::invalid_argument("unsupported audio");
      }
      length = int64_t(buffered.frames());
    }
    expect(length > 0, "empty audio stream");
  }
  int64_t sampleAt(size_t i) const {
    return Timestamp{track->presentationTime(i), track->timeBase()}
        .rescale({1, info.rate})
        .ticks;
  }
  void seek(int64_t position) {
    expect(position >= 0 && position <= length, "audio seek out of range");
    cursor = position;
    if (!track)
      return;
    size_t first = 0, last = track->samples.size();
    while (first < last) {
      auto mid = first + (last - first) / 2;
      if (sampleAt(mid) <= position)
        first = mid + 1;
      else
        last = mid;
    }
    // Rebuild overlap from the block preceding the requested packet.
    next = first >= 2 ? first - 2 : 0;
    decoder.emplace(AacConfig{info.rate, info.channels});
    from = to = 0;
  }
  void fill(std::span<float> output, int64_t end, const Job &job) {
    auto dest = std::max(cursor, info.start.rescale({1, info.rate}).ticks);
    while (dest < end) {
      job.check();
      if (dest >= to) {
        if (next == track->samples.size())
          return;
        auto &packet = track->samples.at(next);
        from = sampleAt(next);
        if (from >= length) {
          to = length;
          return;
        }
        int64_t duration = Timestamp{packet.duration, track->timeBase()}
                               .rescale({1, info.rate})
                               .ticks;
        to = from + std::min<int64_t>({1024, duration,
                                       INT64_MAX - std::max<int64_t>(from, 0)});
        buffered = decoder->decode(packet.bytes(source.bytes()));
        ++next;
        if (dest >= to)
          continue;
      }
      dest = std::max(dest, from);
      if (dest >= end)
        return;
      auto last = std::min(to, end);
      std::copy_n(buffered.samples.data() + size_t(dest - from) * info.channels,
                  size_t(last - dest) * info.channels,
                  output.data() + size_t(dest - cursor) * info.channels);
      dest = last;
    }
  }
};
AudioReader::AudioReader(Media input, StreamIndex index)
    : impl(std::make_unique<Impl>(std::move(input), index)) {}
AudioReader::~AudioReader() = default;
const Stream &AudioReader::stream() const { return impl->info; }
int64_t AudioReader::frames() const { return impl->length; }
int64_t AudioReader::position() const { return impl->cursor; }
void AudioReader::seek(int64_t frame) { impl->seek(frame); }
Audio AudioReader::read(size_t frames, const Job &job) {
  job.check();
  auto &d = *impl;
  auto count = std::min<uint64_t>(frames, uint64_t(d.length - d.cursor));
  Audio result{d.info.rate, d.info.channels, {}};
  if (!count)
    return result;
  expect(count <= 128 * 1024 * 1024 / result.channels,
         "audio read exceeds sample budget");
  size_t n = size_t(count) * result.channels;
  size_t start = size_t(d.cursor) * result.channels;
  if (auto w = d.source.wave()) {
    unsigned width = bits(w->format) / 8;
    result.samples = decodePcm(
        d.source.bytes().subspan(w->offset + start * width, n * width),
        w->format);
  } else if (d.track) {
    result.samples.resize(n);
    d.fill(result.samples, d.cursor + int64_t(count), job);
  } else {
    result.samples.assign(d.buffered.samples.data() + start,
                          d.buffered.samples.data() + start + n);
  }
  d.cursor += int64_t(count);
  job.check();
  return result;
}
Waveform waveform(Media input, size_t buckets, StreamIndex index,
                  const Job &job) {
  job.check();
  expect(buckets >= 1 && buckets <= 8192,
         "expected 1 to 8192 waveform buckets");
  AudioReader reader(std::move(input), index);
  auto &s = reader.stream();
  auto total = size_t(reader.frames());
  size_t width = 1 + (total - 1) / buckets;
  Waveform out{s.rate, s.channels, width,
               Peaks(s.channels, std::vector<Peak>(buckets))};
  std::vector<double> sums(s.channels);
  size_t pos = 0;
  while (pos < total) {
    auto block = reader.read(8192, job);
    for (size_t k = 0; k < block.samples.size(); k += s.channels, pos++) {
      size_t bucket = pos / width, offset = pos % width;
      for (unsigned c = 0; c < s.channels; c++) {
        float value = block.samples[k + c];
        expect(std::isfinite(value), "nonfinite waveform sample");
        auto &p = out.peaks[c][bucket];
        if (!offset) {
          p.min = p.max = value;
          sums[c] = 0;
        }
        p.min = std::min(p.min, value);
        p.max = std::max(p.max, value);
        sums[c] += double(value) * value;
        if (offset + 1 == width || pos + 1 == total)
          p.rms = float(std::sqrt(sums[c] / double(offset + 1)));
      }
    }
    job.report(
        Timestamp{int64_t(pos), {1, s.rate}}.rescale(microseconds).ticks,
        Timestamp{int64_t(total), {1, s.rate}}.rescale(microseconds).ticks);
  }
  return out;
}
WaveExport exportWave(Media input, ByteSink sink, Pcm format,
                      StreamIndex stream, const Job &job) {
  job.check();
  expect(bool(sink), "missing WAV sink");
  AudioReader reader(std::move(input), stream);
  auto &s = reader.stream();
  auto count = reader.frames();
  auto time = [&](int64_t frame) {
    return Timestamp{frame, {1, s.rate}}.rescale(microseconds).ticks;
  };
  sink(waveHeader(s.rate, s.channels, uint64_t(count), format));
  while (reader.position() < count) {
    auto part = reader.read(8192, job);
    sink(encodePcm(part.samples, format));
    job.report(time(reader.position()), time(count));
  }
  if ((uint64_t(count) * s.channels * (bits(format) / 8)) & 1u)
    sink(Bytes{0});
  job.check();
  return {s.rate, s.channels, count};
}
} // namespace ye
