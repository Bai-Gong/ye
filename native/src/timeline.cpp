#include "mix.hpp"
#include "render.hpp"
#include <algorithm>
#include <numeric>
namespace ye {
namespace {
using detail::expect;
Timestamp us(int64_t value) { return {value, microseconds}; }
int order(const TimelineClip &clip) {
  if (auto t = std::get_if<Transform>(&clip.layer))
    return t->z;
  return 0;
}
struct Cursor {
  std::unique_ptr<detail::VideoSampler> video;
  std::unique_ptr<detail::MixCursor> audio;
  Timestamp last{};
  const Image *source(const TimelineClip &clip, Timestamp time,
                      const Job &job) {
    if (auto still = std::get_if<Still>(&clip.input))
      return still->get();
    auto &media = std::get<Media>(clip.input);
    auto &stream = media.header().select(TrackKind::Video, clip.stream);
    auto offset = us(clip.sourceInUs - clip.startUs);
    if (compareSum(time, offset, stream.start) < 0)
      return nullptr;
    if (!video || time < last || compareSum(time, us(-2000000), last) > 0) {
      auto target =
          us(time.rescale(microseconds, Rounding::Down).ticks + offset.ticks);
      video = std::make_unique<detail::VideoSampler>(
          media, clip.stream, stream.start, stream.end(), target);
    }
    last = time;
    auto result = video->at(time, offset, false, job);
    if (!result)
      throw std::invalid_argument("no frame available at timeline position");
    if (result->color.transfer == 16 || result->color.transfer == 18)
      throw std::invalid_argument("HDR compositing unsupported");
    return result;
  }
};
} // namespace
struct TimelineRenderer::Impl {
  Timeline spec;
  std::vector<size_t> orderByZ;
  std::vector<Cursor> cursors;
  int64_t soundLength;
  explicit Impl(Timeline timeline)
      : spec(std::move(timeline)), orderByZ(spec.clips.size()),
        cursors(spec.clips.size()) {
    if (spec.video.color.matrix == 2)
      spec.video.color = {1, 1, 1, 1};
    auto issues = checkTimeline(spec);
    if (!issues.empty())
      throw std::invalid_argument(issues.front());
    std::iota(orderByZ.begin(), orderByZ.end(), 0);
    std::stable_sort(orderByZ.begin(), orderByZ.end(), [&](auto a, auto b) {
      return order(spec.clips[a]) < order(spec.clips[b]);
    });
    soundLength =
        us(spec.durationUs).rescale({1, timelineRate}, Rounding::Up).ticks;
  }
};
TimelineRenderer::TimelineRenderer(Timeline timeline)
    : impl(std::make_unique<Impl>(std::move(timeline))) {}
TimelineRenderer::~TimelineRenderer() = default;
const Timeline &TimelineRenderer::timeline() const { return impl->spec; }
Image TimelineRenderer::frame(Timestamp time, const Job &job) {
  job.check();
  auto &spec = timeline();
  expect(time >= us(0) && time < us(spec.durationUs), "frame outside timeline");
  Image canvas(Pixel::Rgba8, spec.video.width, spec.video.height);
  canvas.color = spec.video.color;
  auto dst = canvas.writable();
  for (size_t i = 3; i < dst.size(); i += 4)
    dst[i] = 255;
  for (auto i : impl->orderByZ) {
    auto &clip = spec.clips[i];
    auto &cursor = impl->cursors[i];
    if (!std::holds_alternative<Transform>(clip.layer))
      continue;
    if (time < us(clip.startUs) || time >= us(clip.endUs)) {
      cursor.video.reset();
      continue;
    }
    auto transform = std::get<Transform>(evaluate(clip, time));
    if (transform.opacity == 0)
      continue;
    job.check();
    try {
      auto src = cursor.source(clip, time, job);
      if (!src)
        continue;
      if (src->format() == Pixel::Rgba8)
        blend(canvas, *src, transform);
      else
        blend(canvas, convert(*src, Pixel::Rgba8), transform);
    } catch (...) {
      cursor.video.reset();
      throw;
    }
  }
  job.check();
  return canvas;
}
Audio TimelineRenderer::audio(int64_t first, size_t count, const Job &job) {
  job.check();
  expect(first >= 0 && first <= impl->soundLength &&
             count <= uint64_t(impl->soundLength - first) &&
             count <= 16 * 1024 * 1024,
         "audio window outside timeline or too large");
  Audio out{timelineRate, 2, std::vector<float>(count * 2)};
  if (!timeline().audioKbps || !count)
    return out;
  const Rational base{1, timelineRate};
  Timestamp begin{first, base}, end{first + int64_t(count), base};
  std::vector<detail::StereoSample> mixed(count);
  for (auto i : impl->orderByZ) {
    auto &clip = timeline().clips[i];
    auto &cursor = impl->cursors[i];
    if (!std::holds_alternative<AudioMix>(clip.layer))
      continue;
    if (begin >= us(clip.endUs) || end <= us(clip.startUs)) {
      cursor.audio.reset();
      continue;
    }
    job.check();
    try {
      if (!cursor.audio)
        cursor.audio = std::make_unique<detail::MixCursor>(clip);
      cursor.audio->mix(clip, first, mixed, job);
    } catch (...) {
      cursor.audio.reset();
      throw;
    }
  }
  for (size_t i = 0; i < count; i++)
    for (unsigned c = 0; c < 2; c++)
      out.samples[2 * i + c] = float(std::clamp(mixed[i][c], -1., 1.));
  job.check();
  return out;
}
namespace {
detail::RenderPlan plan(TimelineRenderer &renderer) {
  auto &spec = renderer.timeline();
  auto duration = us(spec.durationUs);
  auto frames = duration.rescale(spec.video.rate.inverse(), Rounding::Up).ticks;
  detail::RenderPlan out;
  out.video.emplace(
      detail::VideoFeed{spec.video, us(0), duration, frames,
                        [&](int64_t, Timestamp time, const Job &job) {
                          return renderer.frame(time, job);
                        }});
  if (spec.audioKbps) {
    auto count = duration.rescale({1, timelineRate}, Rounding::Up).ticks;
    out.audio.push_back({{timelineRate, 2},
                         count,
                         *spec.audioKbps,
                         [&](int64_t first, size_t n, const Job &job) {
                           return renderer.audio(first, n, job);
                         }});
  }
  out.totalUs = spec.durationUs;
  return out;
}
} // namespace
ConvertStats TimelineRenderer::renderFrames(const FrameSink &sink,
                                            const Job &job) {
  auto output = plan(*this);
  return detail::render(output, {}, Mp4Layout::Progressive, sink, job);
}
ConvertStats TimelineRenderer::render(ByteSink sink, const Job &job,
                                      Mp4Layout layout) {
  auto output = plan(*this);
  return detail::render(output, std::move(sink), layout, {}, job);
}
} // namespace ye
