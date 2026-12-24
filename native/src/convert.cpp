#include "render.hpp"
namespace ye {
using detail::expect;
Image VideoChain::apply(Image image) const {
  if (format && image.format() != *format)
    image = convert(image, *format);
  if (size && (image.width() != size->width || image.height() != size->height))
    image = scale(image, size->width, size->height);
  return image;
}
namespace {
void decodable(const Stream &s) {
  if (!s.decoderIssue.empty())
    throw std::invalid_argument(s.decoderIssue);
}
H264Settings outputVideo(const Stream &s, const ConvertOptions &o) {
  decodable(s);
  auto size = o.size.value_or(Size{s.displayWidth(), s.displayHeight()});
  auto rate =
      o.frameRate.value_or(s.frameRate.num() > 0 ? s.frameRate : Rational{25});
  expect(s.duration.ticks > 0, "video duration required");
  return {size.width, size.height, rate,      o.gop,
          o.mode,     o.quality,   o.bitrate, s.color};
}
std::vector<const Stream *> audioTracks(const Media &input,
                                        const ConvertOptions &o) {
  if (o.audio.mode == AudioMode::Drop)
    return {};
  auto &header = input.header();
  if (o.audioStream)
    return {&header.select(TrackKind::Audio, o.audioStream)};
  std::vector<const Stream *> tracks;
  for (auto &s : header.streams)
    if (s.kind == TrackKind::Audio)
      tracks.push_back(&s);
  return tracks;
}
AacConfig outputAudio(const Stream &s, const AudioSettings &settings) {
  return settings.output.value_or(AacConfig{s.rate, s.channels});
}
struct Recode {
  AudioReader reader;
  AacConfig config;
  std::optional<Resampler> sampler;
  std::vector<float> carry;
  size_t offset = 0;
  Recode(Media input, const Stream &s, AacConfig target)
      : reader(std::move(input), s.index), config(target) {
    if (s.rate != config.rate || s.channels != config.channels)
      sampler.emplace(s.rate, config.rate, s.channels, config.channels);
  }
  Audio read(size_t frames, const Job &job) {
    if (!sampler)
      return reader.read(frames, job);
    size_t samples = frames * config.channels;
    Audio result{config.rate, config.channels, {}};
    result.samples.reserve(samples);
    while (result.samples.size() < samples) {
      if (offset == carry.size()) {
        auto pcm = reader.read(4096, job);
        carry = pcm.samples.empty() ? sampler->finish()
                                    : sampler->push(pcm.samples);
        offset = 0;
        expect(!carry.empty() || !pcm.samples.empty(), "short resampled audio");
        if (carry.empty())
          continue;
      }
      auto amount =
          std::min(samples - result.samples.size(), carry.size() - offset);
      result.samples.insert(result.samples.end(), carry.data() + offset,
                            carry.data() + offset + amount);
      offset += amount;
    }
    return result;
  }
};
detail::RenderPlan planFor(const Media &input, const ConvertOptions &o,
                           const Job &job) {
  detail::RenderPlan plan;
  if (o.video) {
    auto &s = input.header().select(TrackKind::Video, o.videoStream);
    auto settings = outputVideo(s, o);
    auto source = std::make_shared<detail::VideoSampler>(input, s.index,
                                                         s.start, s.end());
    auto n = s.duration.rescale(settings.rate.inverse(), Rounding::Up).ticks;
    auto frame = [source, settings, start = s.start](int64_t, Timestamp time,
                                                     const Job &job) -> Image {
      auto image = source->at(time, start, true, job);
      expect(image, "video contains no displayable frames");
      if (image->width() != settings.width ||
          image->height() != settings.height)
        return scale(*image, settings.width, settings.height);
      return *image;
    };
    plan.video.emplace(
        detail::VideoFeed{settings, s.start, s.duration, n, frame});
    plan.totalUs = s.end().rescale(microseconds).ticks;
  }
  for (auto s : audioTracks(input, o)) {
    job.check();
    auto cfg = outputAudio(*s, o.audio);
    if (o.audio.mode == AudioMode::Copy) {
      plan.audio.push_back(
          {cfg, 0, 0, {}, &input.movie()->tracks.at(s->index), input.bytes()});
      plan.totalUs =
          std::max(plan.totalUs, s->end().rescale(microseconds).ticks);
    } else {
      auto track = std::make_shared<Recode>(input, *s, cfg);
      Timestamp length{track->reader.frames(), {1, s->rate}};
      // Keep empty edits out of the lossy encoder. This prevents AAC
      // window overlap from spreading transients into a silent lead-in.
      auto start = s->start.rescale({1, s->rate}).ticks;
      track->reader.seek(start);
      auto n = Timestamp{length.ticks - start, length.base}
                   .rescale({1, cfg.rate}, Rounding::Up)
                   .ticks;
      plan.audio.push_back({cfg,
                            n,
                            o.audio.kbps,
                            [track](int64_t, size_t count, const Job &job) {
                              return track->read(count, job);
                            },
                            nullptr,
                            {},
                            s->start.rescale({1, cfg.rate}).ticks});
      plan.totalUs = std::max(plan.totalUs, length.rescale(microseconds).ticks);
    }
  }
  return plan;
}
} // namespace
std::vector<std::string> checkConvert(const Media &input,
                                      const ConvertOptions &o) {
  std::vector<std::string> issues;
  auto check = [&](auto validate) {
    try {
      validate();
    } catch (const std::exception &e) {
      issues.emplace_back(e.what());
    }
  };
  if (o.video)
    check([&] {
      auto &stream = input.header().select(TrackKind::Video, o.videoStream);
      H264Encoder encoder(outputVideo(stream, o));
    });
  else if (o.size || o.frameRate || o.bitrate || o.videoStream)
    issues.emplace_back("video options require enabled video output");
  if (o.audio.mode != AudioMode::Aac && o.audio.output)
    issues.emplace_back("audio output settings require AAC encoding");
  if (o.audio.mode == AudioMode::Drop && o.audioStream)
    issues.emplace_back("cannot select a dropped audio stream");
  check([&] {
    auto tracks = audioTracks(input, o);
    expect(o.video || !tracks.empty(), "no output tracks");
    for (auto s : tracks)
      check([&] {
        if (o.audio.mode == AudioMode::Copy) {
          expect(input.movie() && s->codec == Codec::Aac,
                 "MP4 audio copy requires an AAC track");
          auto &t = input.movie()->tracks.at(s->index);
          AacConfig::parseAsc(t.config);
          expect(!t.samples.empty(), "empty audio track");
          int64_t dts = 0;
          for (auto &p : t.samples) {
            expect(p.dts == dts && p.duration &&
                       p.dts <= INT64_MAX - p.duration,
                   "cannot copy discontinuous audio");
            dts += p.duration;
          }
        } else {
          decodable(*s);
          auto cfg = outputAudio(*s, o.audio);
          AacEncoder encoder(cfg, o.audio.kbps);
          if (s->channels != cfg.channels || s->rate != cfg.rate) {
            Resampler verify(s->rate, cfg.rate, s->channels, cfg.channels);
          }
        }
      });
  });
  return issues;
}
ConvertStats convertMedia(Media input, ByteSink sink,
                          const ConvertOptions &options, const Job &job) {
  job.check();
  auto errors = checkConvert(input, options);
  if (!errors.empty())
    throw std::invalid_argument(errors.front());
  auto plan = planFor(input, options, job);
  return detail::render(plan, std::move(sink), options.layout, {}, job);
}
ConvertStats convertFile(const std::filesystem::path &input,
                         const std::filesystem::path &output,
                         const ConvertOptions &options, const Job &job) {
  job.check();
  Media source(input);
  OutputTransaction out(output);
  auto stats = convertMedia(
      source, [&](ByteView data) { out.write(data); }, options, job);
  job.check();
  out.commit();
  return stats;
}
} // namespace ye
namespace ye {
ConvertStats convertFrames(Media input, const VideoChain &chain,
                           const FrameSink &sink, const Job &job) {
  job.check();
  struct Lane {
    unsigned stream;
    std::unique_ptr<VideoReader> video;
    std::unique_ptr<AudioReader> audio;
    std::optional<VideoFrame> pending;
    std::optional<Timestamp> time() const {
      if (video)
        return pending ? pending->pts : std::optional<Timestamp>{};
      if (audio->position() < audio->frames())
        return Timestamp{audio->position(), {1, audio->stream().rate}};
      return {};
    }
  };
  std::vector<Lane> tracks;
  int64_t total = 0;
  for (auto &s : input.header().streams) {
    job.check();
    Lane lane{s.index, {}, {}, {}};
    auto end = s.end();
    if (s.kind == TrackKind::Video && sink.video) {
      lane.video = std::make_unique<VideoReader>(input, s.index);
      lane.pending = lane.video->next(job);
    } else if (s.kind == TrackKind::Audio && sink.audio) {
      lane.audio = std::make_unique<AudioReader>(input, s.index);
      end = {lane.audio->frames(), {1, s.rate}};
    } else
      continue;
    tracks.push_back(std::move(lane));
    total = std::max(total, end.rescale(microseconds).ticks);
  }
  expect(!tracks.empty(), "no streams selected for frame conversion");
  ConvertStats stats{tracks.size(), 0, 0, 0, total};
  job.report(0, total);
  for (;;) {
    job.check();
    Lane *best = nullptr;
    Timestamp pts{};
    for (auto &track : tracks) {
      if (auto time = track.time(); time && (!best || *time < pts)) {
        best = &track;
        pts = *time;
      }
    }
    if (!best)
      break;
    if (best->video) {
      auto &frame = *best->pending;
      expect(frame.duration.has_value(), "missing video duration");
      sink.video(best->stream, pts, *frame.duration,
                 chain.apply(std::move(frame.image)));
      ++stats.videoFrames;
      best->pending = best->video->next(job);
    } else {
      sink.audio(best->stream, pts, best->audio->read(1024, job));
      ++stats.audioFrames;
    }
    stats.processedUs =
        std::clamp(pts.rescale(microseconds).ticks, stats.processedUs, total);
    job.report(stats.processedUs, total);
  }
  stats.processedUs = total;
  job.report(total, total);
  return stats;
}
} // namespace ye
