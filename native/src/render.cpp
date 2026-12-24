#include "render.hpp"
#include <numeric>
namespace ye::detail {
VideoSampler::VideoSampler(Media source, StreamIndex index, Timestamp lo,
                           Timestamp hi, std::optional<Timestamp> seek)
    : reader(std::move(source), index), begin(lo), end(hi) {
  expect(begin < end, "empty source window");
  reader.seek(seek.value_or(lo));
}
const Image *VideoSampler::at(Timestamp time, Timestamp offset, bool holdFirst,
                              const Job &job) {
  for (;;) {
    if (!pending && !drained) {
      pending = reader.next(job);
      if (!pending || *pending->pts >= end) {
        drained = true;
        pending.reset();
      } else if (*pending->pts < begin) {
        pending.reset();
        continue;
      }
    }
    if (!pending || compareSum(time, offset, *pending->pts) < 0)
      break;
    held = std::move(pending);
    pending.reset();
  }
  if (held)
    return &held->image;
  if (holdFirst && pending)
    return &pending->image;
  return nullptr;
}
namespace {
struct VideoOutput {
  VideoFeed &source;
  std::unique_ptr<H264Encoder> encoder;
  int64_t index = 0;
  VideoOutput(VideoFeed &feed, std::vector<Mp4Format> &formats, bool mux)
      : source(feed) {
    auto &s = feed.settings;
    expect(feed.frames > 0 && feed.frame && feed.start.ticks >= 0 &&
               feed.duration.ticks > 0,
           "empty video output");
    if (!mux)
      return;
    encoder = std::make_unique<H264Encoder>(s);
    // Preserve both fractional rates and microsecond edit boundaries when
    // the resulting MP4 clock fits. Each sample duration must fit stts.
    int64_t scale = std::lcm<int64_t>(s.rate.num(), 1000000);
    if (scale > INT32_MAX || scale / s.rate.num() * s.rate.den() > UINT32_MAX)
      scale = s.rate.num();
    auto f = Mp4Format::avc(uint16_t(s.width), uint16_t(s.height),
                            uint32_t(scale), encoder->config());
    f.color = s.color;
    f.leadIn = feed.start.rescale(f.timeBase()).ticks;
    auto duration = feed.duration.rescale(f.timeBase()).ticks;
    expect(duration > 0 && duration <= INT64_MAX - f.leadIn,
           "invalid video presentation duration");
    f.presentationDuration = f.leadIn + duration;
    formats.push_back(std::move(f));
  }
  Timestamp time() const {
    return Timestamp::fromFrame(index, source.settings.rate);
  }
  void emit(Mp4Writer *mux, const FrameSink &frames, const Job &job) {
    const auto &s = source.settings;
    auto image = source.frame(index, time(), job);
    job.check();
    expect(image.width() == s.width && image.height() == s.height,
           "unexpected output frame dimensions");
    if (mux) {
      if (image.format() != Pixel::Yuv420p)
        image = convert(image, Pixel::Yuv420p);
      auto p = encoder->encode(image);
      job.check();
      mux->write(p);
    } else if (frames.video)
      frames.video(0, time(), Timestamp::fromFrame(1, s.rate), image);
    ++index;
  }
};
struct AudioOutput {
  AudioFeed &source;
  std::unique_ptr<AacEncoder> encoder;
  unsigned index;
  int64_t cursor = 0;
  size_t packet = 0;
  bool drained = false;
  AudioOutput(AudioFeed &feed, std::vector<Mp4Format> &formats, bool mux,
              unsigned stream)
      : source(feed), index(stream) {
    if (feed.copy) {
      expect(mux && !feed.copy->samples.empty(),
             "audio copy needs compressed AAC samples");
      auto &f = formats.emplace_back(*feed.copy);
      f.id = 0;
    } else {
      expect(feed.frames > 0 && feed.frames <= INT64_MAX - AacEncoder::delay &&
                 feed.block,
             "empty audio output");
      if (!mux)
        return;
      encoder = std::make_unique<AacEncoder>(feed.config, feed.kbps);
      auto f = Mp4Format::aac(feed.config);
      f.mediaStart = AacEncoder::delay;
      expect(feed.leadIn >= 0 && feed.leadIn <= INT64_MAX - feed.frames,
             "audio presentation overflow");
      f.leadIn = feed.leadIn;
      f.presentationDuration = feed.frames + feed.leadIn;
      formats.push_back(std::move(f));
    }
  }
  Timestamp time() const {
    if (auto t = source.copy)
      return {t->samples.at(packet).dts, t->timeBase()};
    return {int64_t(packet) * 1024, {1, source.config.rate}};
  }
  void emit(Mp4Writer *mux, const FrameSink &frames, const Job &job) {
    if (auto t = source.copy) {
      auto &p = t->samples.at(packet++);
      mux->write(index, p.bytes(source.file), p.dts, p.pts, p.duration,
                 p.keyframe);
      drained = packet == t->samples.size();
      return;
    }
    auto count = size_t(std::min<int64_t>(1024, source.frames - cursor));
    Audio data{source.config.rate, source.config.channels, {}};
    if (count) {
      data = source.block(cursor, count, job);
      expect(data.frames() == count && data.rate == source.config.rate &&
                 data.channels == source.config.channels,
             "unexpected audio output format or length");
    }
    job.check();
    if (mux) {
      auto compressed = encoder->encode(data.samples);
      int64_t dts = time().ticks;
      auto duration =
          std::min<int64_t>(1024, source.frames + AacEncoder::delay - dts);
      job.check();
      mux->write(index, compressed, dts, dts, uint32_t(duration), true);
      drained = !count;
    } else {
      if (frames.audio)
        frames.audio(index, time(), data);
      drained = int64_t(count) == source.frames - cursor;
    }
    cursor += int64_t(count);
    ++packet;
  }
};
} // namespace
ConvertStats render(RenderPlan &plan, ByteSink output, Mp4Layout layout,
                    const FrameSink &frames, const Job &job) {
  job.check();
  const auto streams = plan.audio.size() + plan.video.has_value();
  expect(streams && streams <= 256 && plan.totalUs > 0,
         "empty output or too many streams");
  expect(output || frames.video || frames.audio, "missing output sink");
  ConvertStats stats{streams, 0, 0, 0, plan.totalUs};
  std::optional<VideoOutput> video;
  std::vector<AudioOutput> audio;
  std::vector<Mp4Format> formats;
  if (plan.video)
    video.emplace(*plan.video, formats, bool(output));
  unsigned index = unsigned(plan.video.has_value());
  for (auto &feed : plan.audio)
    audio.emplace_back(feed, formats, bool(output), index++);
  std::unique_ptr<Mp4Writer> mux;
  if (output)
    mux = std::make_unique<Mp4Writer>(std::move(output), std::move(formats),
                                      layout);
  job.report(0, stats.totalUs);
  for (;;) {
    job.check();
    std::optional<Timestamp> best;
    AudioOutput *selected = nullptr;
    if (video && video->index < video->source.frames)
      best = video->time();
    for (auto &track : audio)
      if (!track.drained && (!best || track.time() < *best)) {
        best = track.time();
        selected = &track;
      }
    if (!best)
      break;
    if (selected) {
      selected->emit(mux.get(), frames, job);
      ++stats.audioFrames;
    } else {
      video->emit(mux.get(), frames, job);
      ++stats.videoFrames;
    }
    auto progress =
        std::min(stats.totalUs - 1, best->rescale(microseconds).ticks);
    if (progress > stats.processedUs) {
      stats.processedUs = progress;
      job.report(progress, stats.totalUs);
    }
  }
  job.check();
  if (mux)
    mux->finish();
  stats.processedUs = stats.totalUs;
  job.report(stats.totalUs, stats.totalUs);
  return stats;
}
} // namespace ye::detail
