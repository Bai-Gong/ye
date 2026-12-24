#include "render.hpp"
#include <ye/timeline.hpp>
namespace ye {
namespace {
using detail::expect;
Timestamp us(int64_t tick) { return {tick, microseconds}; }
void advance(int64_t &total, int64_t amount) {
  expect(amount >= 0 && amount <= INT64_MAX - total,
         "composition length overflow");
  total += amount;
}
struct Window {
  const Segment &segment;
  int64_t firstVideo, firstSample, afterSample;
};
struct Composition {
  std::vector<Window> windows;
  H264Settings settings;
  AacConfig config{};
  int64_t videoFrames = 0, audioFrames = 0, length = 0;
  size_t video = 0, audio = 0;
  std::unique_ptr<detail::VideoSampler> sampler;
  std::unique_ptr<AudioReader> reader;
  void append(const Segment &seg, bool sound) {
    expect(seg.inUs >= 0 && seg.outUs > seg.inUs, "invalid trim window");
    auto &header = seg.input.header();
    auto &v = header.select(TrackKind::Video, seg.videoStream);
    if (!v.decoderIssue.empty())
      throw std::invalid_argument(v.decoderIssue);
    expect(seg.outUs <= v.end().rescale(microseconds).ticks,
           "trim exceeds video");
    if (windows.empty() && settings.color.matrix == 2)
      settings.color = v.color;
    auto &window = windows.emplace_back(Window{seg, videoFrames, 0, 0});
    auto duration = seg.outUs - seg.inUs;
    advance(length, duration);
    advance(videoFrames,
            us(duration).rescale(settings.rate.inverse(), Rounding::Up).ticks);
    if (!sound)
      return;
    auto &s = header.select(TrackKind::Audio, seg.audioStream);
    if (!s.decoderIssue.empty())
      throw std::invalid_argument(s.decoderIssue);
    expect(seg.outUs <= s.end().rescale(microseconds).ticks,
           "trim exceeds audio");
    AacConfig format{s.rate, s.channels};
    if (!config.rate)
      config = format;
    expect(format == config,
           "source audio formats differ, use the timeline mixer");
    window.firstSample = us(seg.inUs).rescale({1, s.rate}, Rounding::Up).ticks;
    window.afterSample =
        std::min(us(seg.outUs).rescale({1, s.rate}, Rounding::Up).ticks,
                 s.end().rescale({1, s.rate}).ticks);
    advance(audioFrames, window.afterSample - window.firstSample);
  }
  Image frame(int64_t index, const Job &job) {
    if (video + 1 < windows.size() && windows[video + 1].firstVideo == index) {
      video++;
      sampler.reset();
    }
    const auto &w = windows[video];
    auto &s = w.segment;
    if (!sampler)
      sampler = std::make_unique<detail::VideoSampler>(s.input, s.videoStream,
                                                       us(s.inUs), us(s.outUs));
    Timestamp local = Timestamp::fromFrame(index - w.firstVideo, settings.rate);
    auto image = sampler->at(local, us(s.inUs), true, job);
    expect(image, "no video frames in trim window");
    if (image->width() != settings.width || image->height() != settings.height)
      return scale(*image, settings.width, settings.height);
    return *image;
  }
  Audio block(size_t count, const Job &job) {
    Audio out{config.rate, config.channels, {}};
    out.samples.reserve(count * config.channels);
    while (count) {
      expect(audio < windows.size(), "short composition audio");
      auto &w = windows[audio];
      if (!reader) {
        reader = std::make_unique<AudioReader>(w.segment.input,
                                               w.segment.audioStream);
        reader->seek(w.firstSample);
      }
      auto n = std::min(count, size_t(w.afterSample - reader->position()));
      if (n) {
        auto chunk = reader->read(n, job);
        expect(chunk.frames() == n, "short source audio");
        out.samples.insert(out.samples.end(), chunk.samples.begin(),
                           chunk.samples.end());
        count -= n;
      }
      if (reader->position() == w.afterSample) {
        reader.reset();
        audio++;
      }
    }
    return out;
  }
};
} // namespace
ConvertStats compose(std::span<const Segment> segments,
                     const ComposeSettings &settings, ByteSink sink,
                     const Job &job) {
  job.check();
  expect(!segments.empty() && settings.video.rate.num() > 0,
         "empty composition or invalid frame rate");
  Composition c;
  c.settings = settings.video;
  for (auto &segment : segments) {
    job.check();
    c.append(segment, settings.audioKbps.has_value());
  }
  detail::RenderPlan plan;
  plan.totalUs = c.length;
  // The legacy concatenation contract rounds each segment up separately.
  // Use TimelineRenderer to sample one continuous project clock instead.
  plan.video.emplace(detail::VideoFeed{
      c.settings, us(0), Timestamp::fromFrame(c.videoFrames, c.settings.rate),
      c.videoFrames,
      [&](int64_t n, Timestamp, const Job &job) { return c.frame(n, job); }});
  if (settings.audioKbps)
    plan.audio.push_back(
        {c.config, c.audioFrames, *settings.audioKbps,
         [&](int64_t, size_t n, const Job &job) { return c.block(n, job); }});
  return detail::render(plan, std::move(sink), settings.layout, {}, job);
}
} // namespace ye
