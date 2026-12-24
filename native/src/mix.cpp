#include "mix.hpp"
#include "clock.hpp"
#include <cmath>
#include <numbers>
namespace ye::detail {
namespace {
constexpr int64_t denominator = int64_t(timelineRate) * 1000000;
int64_t atOrAfter(int64_t us, unsigned rate) {
  return Timestamp{us, microseconds}.rescale({1, rate}, Rounding::Up).ticks;
}
} // namespace
MixCursor::MixCursor(const TimelineClip &clip)
    : reader(std::get<Media>(clip.input), clip.stream),
      rate(reader.stream().rate), offset(clip.sourceInUs - clip.startUs),
      firstFrame(atOrAfter(clip.sourceInUs, rate)),
      afterLast(std::min(reader.frames(), atOrAfter(clip.sourceOutUs, rate))) {}
const float *MixCursor::at(int64_t n, const Job &job) {
  if (n < firstFrame || n >= afterLast)
    return nullptr;
  if (start < 0 || n < start ||
      n - start >= int64_t(cache.samples.size() / cache.channels)) {
    // Keep the preceding taps when an interpolation kernel straddles the
    // boundary. Avoid seeking for sequential 1:1 playback.
    auto begin = n;
    if (rate != timelineRate || offset % 125)
      begin = std::max(firstFrame, n - 32);
    if (reader.position() != begin)
      reader.seek(begin);
    cache =
        reader.read(size_t(std::min<int64_t>(8192, afterLast - begin)), job);
    start = begin;
  }
  return cache.samples.data() + size_t(n - start) * cache.channels;
}
std::array<double, 32> MixCursor::kernel(int64_t phase) const {
  std::array<double, 32> weights{};
  double cutoff = std::min(1., double(timelineRate) / rate), norm = 0;
  auto pi = std::numbers::pi;
  for (int i = -15; i <= 16; i++) {
    double d = i - double(phase) / denominator;
    double x = d * cutoff;
    double sinc = std::abs(x) < 1e-12 ? 1. : std::sin(pi * x) / (pi * x);
    double weight = sinc * (.5 + .5 * std::cos(pi * d / 16)) * cutoff;
    weights[unsigned(i + 15)] = weight;
    norm += weight;
  }
  for (auto &w : weights)
    w /= norm;
  return weights;
}
StereoSample MixCursor::sample(int64_t index, const Job &job) {
  // Do not round the clip's microsecond offset to a whole input sample.
  Wide phase = (Wide(index) * 1000000 + Wide(offset) * timelineRate) * rate;
  auto center = int64_t(phase / denominator),
       frac = int64_t(phase % denominator);
  auto lastChannel = reader.stream().channels - 1;
  if (!frac && rate <= timelineRate) {
    if (auto ptr = at(center, job))
      return {ptr[0], ptr[lastChannel]};
    return {};
  }
  auto it = kernels.find(frac);
  if (it == kernels.end()) {
    if (kernels.size() == 1024)
      kernels.clear();
    it = kernels.emplace(frac, kernel(frac)).first;
  }
  StereoSample result{};
  for (int k = -15; k <= 16; k++) {
    if (auto p = at(center + k, job)) {
      double w = it->second[unsigned(k + 15)];
      result[0] += p[0] * w;
      result[1] += p[lastChannel] * w;
    }
  }
  return result;
}
void MixCursor::mix(const TimelineClip &clip, int64_t first,
                    std::span<StereoSample> out, const Job &job) {
  auto lo = std::max(first, atOrAfter(clip.startUs, timelineRate));
  auto hi = std::min(first + int64_t(out.size()),
                     atOrAfter(clip.endUs, timelineRate));
  for (int64_t index = lo; index < hi; index++) {
    if (!(index % 1024))
      job.check();
    auto value = sample(index, job);
    auto state = std::get<AudioMix>(evaluate(clip, {index, {1, timelineRate}}));
    auto &dest = out[size_t(index - first)];
    dest[0] += value[0] * state.gain * (1 - std::max(0., state.pan));
    dest[1] += value[1] * state.gain * (1 + std::min(0., state.pan));
  }
}
} // namespace ye::detail
