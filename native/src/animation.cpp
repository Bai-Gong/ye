#include "clock.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <ye/timeline.hpp>
namespace ye {
namespace {
using detail::Wide;
struct Local {
  Wide num;
  int64_t den;
  Local(Timestamp t, int64_t start)
      : num(Wide(t.ticks) * t.base.num() * 1000000 -
            Wide(start) * t.base.den()),
        den(t.base.den()) {}
  double sample(const Curve &curve, double fallback) const {
    if (curve.empty())
      return fallback;
    auto it = std::upper_bound(
        curve.begin(), curve.end(), num,
        [&](Wide t, const Keyframe &p) { return t < Wide(p.timeUs) * den; });
    if (it == curve.begin())
      return it->value;
    auto &left = *(it - 1);
    if (it == curve.end() || left.interpolation == Interpolation::Hold)
      return left.value;
    double alpha = double(num - Wide(left.timeUs) * den) /
                   double((Wide(it->timeUs) - left.timeUs) * den);
    return std::lerp(left.value, it->value, alpha);
  }
  double fade(const ClipAnimation &a, int64_t length) const {
    double gain = 1;
    if (a.fadeInUs > 0)
      gain *= std::clamp(double(num) / double(Wide(a.fadeInUs) * den), 0., 1.);
    if (a.fadeOutUs > 0)
      gain *= std::clamp(double(Wide(length) * den - num) /
                             double(Wide(a.fadeOutUs) * den),
                         0., 1.);
    return gain;
  }
};
bool unit(double x) { return x >= 0 && x <= 1; }
bool validTransform(const Transform &t) {
  return std::isfinite(t.x) && std::isfinite(t.y) &&
         std::isfinite(t.rotation) && std::isfinite(t.scale) && t.scale > 0 &&
         unit(t.opacity);
}
bool validMix(const AudioMix &m) {
  return m.gain >= 0 && m.gain <= 2 && m.pan >= -1 && m.pan <= 1;
}
void checkClip(const TimelineClip &clip, int64_t length,
               std::vector<std::string> &issues, size_t n) {
  auto add = [&](const std::string &s) {
    issues.push_back("clip " + std::to_string(n + 1) + ": " + s);
  };
  if (clip.sourceInUs < 0 || clip.sourceOutUs <= clip.sourceInUs ||
      clip.startUs < 0 || clip.endUs <= clip.startUs || clip.endUs > length ||
      clip.sourceOutUs - clip.sourceInUs != clip.endUs - clip.startUs) {
    add("source and timeline windows must be positive, equal and within "
        "bounds");
    return;
  }
  auto video = std::get_if<Transform>(&clip.layer);
  if (video && !validTransform(*video))
    add("invalid transform");
  if (!video && !validMix(std::get<AudioMix>(clip.layer)))
    add("invalid gain or pan");
  auto &a = clip.animation;
  auto duration = clip.endUs - clip.startUs;
  if (a.fadeInUs < 0 || a.fadeOutUs < 0 || a.fadeInUs > duration - a.fadeOutUs)
    add("invalid fade lengths");
  auto curve = [&](const Curve &track, const char *name, bool picture,
                   auto valid) {
    if (track.empty())
      return;
    int64_t previous = -1;
    for (auto &k : track) {
      if (bool(video) != picture || k.timeUs <= previous ||
          k.timeUs > duration || !std::isfinite(k.value) || !valid(k.value) ||
          (k.interpolation != Interpolation::Linear &&
           k.interpolation != Interpolation::Hold)) {
        add(std::string("invalid keyframes for ") + name);
        break;
      }
      previous = k.timeUs;
    }
  };
  auto any = [](double) { return true; };
  curve(a.x, "x", true, any);
  curve(a.y, "y", true, any);
  curve(a.rotation, "rotation", true, any);
  curve(a.scale, "scale", true, [](double v) { return v > 0; });
  curve(a.opacity, "opacity", true, unit);
  curve(a.gain, "gain", false, [](double v) { return v >= 0 && v <= 2; });
  curve(a.pan, "pan", false, [](double v) { return v >= -1 && v <= 1; });
  if (auto still = std::get_if<Still>(&clip.input)) {
    if (!video || clip.stream || !*still || (*still)->format() != Pixel::Rgba8)
      add("still layer requires RGBA");
    return;
  }
  try {
    auto &s =
        std::get<Media>(clip.input)
            .header()
            .select(video ? TrackKind::Video : TrackKind::Audio, clip.stream);
    if (!s.decoderIssue.empty())
      add(s.decoderIssue);
    if (s.duration.ticks > 0 &&
        clip.sourceOutUs > s.end().rescale(microseconds).ticks)
      add("source window exceeds duration");
    if (video && (s.color.transfer == 16 || s.color.transfer == 18))
      add("HDR compositing unsupported");
    if (!video &&
        (s.channels < 1 || s.channels > 2 || s.rate < 7350 || s.rate > 384000))
      add("expected mono or stereo audio at 7350 to 384000 Hz");
  } catch (const std::exception &e) {
    add(e.what());
  }
}
} // namespace
std::vector<std::string> checkTimeline(const Timeline &timeline) {
  std::vector<std::string> issues;
  if (timeline.durationUs <= 0)
    issues.emplace_back("timeline duration must be positive");
  try {
    H264Encoder check(timeline.video);
    Timestamp length{timeline.durationUs, microseconds};
    length.rescale(timeline.video.rate.inverse(), Rounding::Up);
    if (timeline.audioKbps) {
      AacEncoder sound({timelineRate, 2}, *timeline.audioKbps);
      length.rescale({1, timelineRate}, Rounding::Up);
    }
  } catch (const std::exception &e) {
    issues.emplace_back(e.what());
  }
  for (size_t n = 0; n < timeline.clips.size(); n++)
    checkClip(timeline.clips[n], timeline.durationUs, issues, n);
  return issues;
}
Layer evaluate(const TimelineClip &clip, Timestamp t) {
  if (clip.endUs <= clip.startUs || clip.startUs < 0)
    throw std::invalid_argument("invalid clip interval");
  Local local(t, clip.startUs);
  auto &a = clip.animation;
  auto fade = local.fade(a, clip.endUs - clip.startUs);
  if (auto v = std::get_if<Transform>(&clip.layer))
    return Transform{local.sample(a.x, v->x),
                     local.sample(a.y, v->y),
                     local.sample(a.scale, v->scale),
                     local.sample(a.rotation, v->rotation),
                     local.sample(a.opacity, v->opacity) * fade,
                     v->z};
  auto &mix = std::get<AudioMix>(clip.layer);
  return AudioMix{local.sample(a.gain, mix.gain) * fade,
                  local.sample(a.pan, mix.pan)};
}
void blend(Image &canvas, const Image &source, const Transform &t) {
  if (!validTransform(t) || canvas.format() != Pixel::Rgba8 ||
      source.format() != Pixel::Rgba8 || &canvas == &source)
    throw std::invalid_argument(
        "expected distinct RGBA images and a valid transform");
  if (t.opacity == 0)
    return;
  auto w = canvas.width(), h = canvas.height(), sw = source.width(),
       sh = source.height();
  auto dst = canvas.writable().data();
  auto src = source.bytes().data();
  if (t.rotation == 0 && t.scale == 1 && t.x == 0 && t.y == 0 && w == sw &&
      h == sh) {
    for (size_t i = 0; i < canvas.bytes().size(); i += 4) {
      if (t.opacity == 1 && src[i + 3] == 255)
        std::copy_n(src + i, 4, dst + i);
      else {
        double a = t.opacity * src[i + 3] / 255;
        for (unsigned c = 0; c < 3; c++)
          dst[i + c] =
              uint8_t(std::round(src[i + c] * a + dst[i + c] * (1 - a)));
        dst[i + 3] = 255;
      }
    }
    return;
  }
  auto angle = t.rotation * (std::numbers::pi / 180.);
  double sine = std::sin(angle), cosine = std::cos(angle);
  for (unsigned y = 0; y < h; y++)
    for (unsigned x = 0; x < w; x++) {
      double dx = x + .5 - w * .5 - t.x, dy = y + .5 - h * .5 - t.y;
      double sx = (cosine * dx + sine * dy) / t.scale + sw * .5 - .5;
      double sy = (-sine * dx + cosine * dy) / t.scale + sh * .5 - .5;
      if (!(sx >= -.5 && sy >= -.5 && sx < sw - .5 && sy < sh - .5))
        continue;
      sx = std::clamp(sx, 0., sw - 1.);
      sy = std::clamp(sy, 0., sh - 1.);
      unsigned ix = unsigned(sx), iy = unsigned(sy);
      double fx = sx - ix, fy = sy - iy;
      double rgba[4]{};
      auto accumulate = [&](unsigned u, unsigned v, double weight) {
        auto block = src + (size_t(v) * sw + u) * 4;
        for (unsigned c = 0; c < 4; c++)
          rgba[c] += block[c] * weight;
      };
      auto right = std::min(sw - 1, ix + 1), bottom = std::min(sh - 1, iy + 1);
      accumulate(ix, iy, (1 - fx) * (1 - fy));
      accumulate(right, iy, fx * (1 - fy));
      accumulate(ix, bottom, (1 - fx) * fy);
      accumulate(right, bottom, fx * fy);
      auto out = dst + (size_t(y) * w + x) * 4;
      double alpha = t.opacity * rgba[3] / 255;
      for (unsigned c = 0; c < 3; c++)
        out[c] = uint8_t(std::clamp(
            std::round(rgba[c] * alpha + out[c] * (1 - alpha)), 0., 255.));
      out[3] = 255;
    }
}
} // namespace ye
