#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <ye/filter.hpp>
namespace ye {
namespace {
void check(bool ok, const char *what) {
  if (!ok)
    throw std::invalid_argument(what);
}
void validate(std::span<const float> input, unsigned channels) {
  check(channels && channels <= 32 && input.size() % channels == 0,
        "invalid channel layout");
  check(std::all_of(input.begin(), input.end(),
                    [](auto s) { return std::isfinite(s); }),
        "non-finite PCM");
}
constexpr double pi = std::numbers::pi;
double sinc(double x) { return std::abs(x) < 1e-10 ? 1 : std::sin(x) / x; }
size_t ceilDivide(size_t n, size_t d) { return n / d + size_t(n % d != 0); }
Peaks peaks(std::span<const float> input, unsigned channels, size_t amount,
            bool fixed) {
  validate(input, channels);
  check(amount != 0, "zero bucket count or width");
  size_t frames = input.size() / channels;
  if (!frames)
    return {};
  auto width = fixed ? ceilDivide(frames, amount) : amount,
       count = fixed ? amount : ceilDivide(frames, amount);
  check(count <= 8 * 1024 * 1024 / channels, "waveform exceeds bucket limit");
  Peaks buckets(channels, std::vector<Peak>(count));
  size_t position = 0;
  for (size_t b = 0; b < count; b++) {
    if (position == frames)
      break;
    size_t step = std::min(width, frames - position);
    for (unsigned c = 0; c < channels; c++) {
      float lo = input[position * channels + c], hi = lo;
      double sum = 0;
      for (size_t i = 0; i < step; i++) {
        float v = input[(position + i) * channels + c];
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        sum += double(v) * v;
      }
      buckets[c][b] = {lo, hi, float(std::sqrt(sum / double(step)))};
    }
    position += step;
  }
  return buckets;
}
} // namespace
Peaks peaksByCount(std::span<const float> input, unsigned c, size_t n) {
  return peaks(input, c, n, true);
}
Peaks peaksBySize(std::span<const float> input, unsigned c, size_t n) {
  return peaks(input, c, n, false);
}
float volumeGain(float db) {
  float gain = std::pow(10.f, db / 20);
  check(std::isfinite(db) && std::isfinite(gain), "invalid decibels");
  return gain;
}
std::vector<float> volume(std::span<const float> input, float gain) {
  check(std::isfinite(gain), "invalid gain");
  std::vector<float> out;
  out.reserve(input.size());
  for (auto v : input) {
    check(std::isfinite(v * gain), "invalid sample");
    out.push_back(std::clamp(v * gain, -1.f, 1.f));
  }
  return out;
}
Resampler::Resampler(uint32_t inputRate, uint32_t outputRate,
                     unsigned inputChannels, unsigned outputChannels)
    : inRate(inputRate), outRate(outputRate), inCh(inputChannels),
      outCh(outputChannels) {
  check(inRate >= 7350 && outRate >= 7350 && inRate <= 384000 &&
            outRate <= 384000 && (inCh == 1 || inCh == 2) &&
            (outCh == 1 || outCh == 2),
        "unsupported streaming format");
  auto div = std::gcd(inRate, outRate);
  inRate /= div;
  outRate /= div;
  if (outRate <= 2048)
    for (uint32_t i = 0; i < outRate; i++)
      weights.push_back(kernel(i));
}
std::array<double, 32> Resampler::kernel(uint32_t frac) const {
  std::array<double, 32> w{};
  double norm = 0;
  auto cutoff = std::min(double(outRate) / inRate, 1.);
  for (unsigned i = 0; i < w.size(); i++) {
    double d = double(i) - 15 - double(frac) / outRate;
    w[i] = sinc(pi * (d * cutoff)) * (.5 + .5 * std::cos(pi * d / 16)) * cutoff;
    norm += w[i];
  }
  for (auto &v : w)
    v /= norm;
  return w;
}
void Resampler::drain(std::vector<float> &out) {
  while (center < received && (finished || center + 16 < received)) {
    std::array<double, 2> v{};
    auto k = weights.empty() ? kernel(phase) : weights[phase];
    for (unsigned i = 0; i < 32; i++) {
      int64_t pos = center + int(i) - 15;
      if (pos < base || pos >= received)
        continue;
      auto src = queue[size_t(pos - base)];
      for (unsigned c = 0; c < 2; c++)
        v[c] += k[i] * src[c];
    }
    if (outCh == 1)
      out.push_back(float((v[0] + v[1]) * .5));
    else {
      out.push_back(float(v[0]));
      out.push_back(float(v[1]));
    }
    phase += inRate;
    center += phase / outRate;
    phase %= outRate;
    while (!queue.empty() && base < center - 16) {
      queue.pop_front();
      ++base;
    }
  }
}
std::vector<float> Resampler::push(std::span<const float> input) {
  check(!finished, "resampler already finished");
  validate(input, inCh);
  check(input.size() / inCh <= uint64_t(INT64_MAX - 100 - received),
        "resampler clock overflow");
  std::vector<float> out;
  for (size_t i = 0; i < input.size(); i += inCh) {
    queue.push_back({input[i], input[i + inCh - 1]});
    ++received;
    if (queue.size() >= 1024)
      drain(out);
  }
  drain(out);
  return out;
}
std::vector<float> Resampler::finish() {
  std::vector<float> out;
  finished = true;
  drain(out);
  queue.clear();
  return out;
}
Audio resample(const Audio &a, uint32_t target, size_t budget) {
  auto frames = a.frames();
  validate(a.samples, a.channels);
  check(frames && a.rate >= 7350 && a.rate <= 384000 && target >= 7350 &&
            target <= 384000,
        "unsupported sample rate");
  double ratio = double(target) / a.rate;
  double total = std::max(1., std::round(double(frames) * ratio));
  check(total <= double(budget / a.channels), "resampling exceeds budget");
  if (a.rate == target)
    return a;
  double cutoff = std::min(1., ratio) * .95;
  int radius = int(std::ceil(16 / cutoff));
  Audio result{target, a.channels, {}};
  result.samples.reserve(size_t(total) * a.channels);
  // Each rational phase is reused for full-file resampling. The boundary
  // weights are renormalized over real input samples, unlike the timeline.
  auto phases = target / std::gcd(target, a.rate);
  std::vector<std::vector<double>> tables;
  if (phases <= 2048)
    tables.resize(phases);
  std::vector<double> scratch;
  for (size_t i = 0; i < size_t(total); i++) {
    auto src = uint64_t(i) * a.rate;
    auto center = int64_t(src / target);
    double frac = double(src % target) / target;
    auto &table = tables.empty() ? scratch : tables[i % phases];
    if (tables.empty() || table.empty()) {
      table.resize(size_t(radius) * 2);
      for (int j = -radius + 1; j <= radius; j++) {
        auto d = j - frac;
        table[size_t(j + radius - 1)] =
            sinc(pi * cutoff * d) * (.5 + .5 * std::cos(pi * d / radius));
      }
    }
    std::array<double, 32> ch{};
    double norm = 0;
    for (int j = 1 - radius; j <= radius; j++) {
      if (center + j < 0 || size_t(center + j) >= frames)
        continue;
      auto weight = table[size_t(j + radius - 1)];
      auto at = size_t(center + j) * a.channels;
      norm += weight;
      for (unsigned c = 0; c < a.channels; c++)
        ch[c] += weight * a.samples[at + c];
    }
    check(std::abs(norm) > 1e-12, "empty filter window");
    for (unsigned c = 0; c < a.channels; c++)
      result.samples.push_back(float(ch[c] / norm));
  }
  return result;
}
Audio remix(const Audio &a, uint16_t target) {
  auto n = a.frames();
  validate(a.samples, a.channels);
  if (target == a.channels)
    return a;
  check(target == 1 || target == 2, "expected mono or stereo output");
  Audio out{a.rate, target, {}};
  out.samples.reserve(n * target);
  for (size_t f = 0; f < n; f++) {
    auto src = a.samples.data() + f * a.channels;
    if (target == 1)
      out.samples.push_back(
          float(std::accumulate(src, src + a.channels, 0.) / a.channels));
    else {
      out.samples.push_back(src[0]);
      out.samples.push_back(src[std::min(1, a.channels - 1)]);
    }
  }
  return out;
}
} // namespace ye
