#include "check.hpp"
#include <cmath>
#include <limits>
#include <ye/filter.hpp>
using namespace ye;
int main() {
  for (auto ch : {1, 2, 6, 8, 32}) {
    Audio a{48000, uint16_t(ch), std::vector<float>(size_t(ch) * 87)};
    a.samples.front() = -.25f;
    a.samples.back() = .5f;
    for (auto fmt : {Pcm::U8, Pcm::S16, Pcm::S24, Pcm::F32}) {
      auto wave = encodeWave(a, fmt);
      CHECK(decodeWave(wave).samples == a.samples);
      CHECK(inspectWave(wave).channels == ch);
    }
  }
  std::vector<float> data{-.5f, 1.f, .25f, .5f,  1.f,
                          .5f,  0.f, -.5f, .25f, .25f};
  auto p = peaksBySize(data, 2, 2);
  CHECK(p.size() == 2 && p[0].size() == 3);
  CHECK(p[0][0].min == -.5f && p[0][0].max == .25f);
  CHECK(std::abs(p[0][0].rms - std::sqrt(.15625)) < 1e-6);
  CHECK(p[1][2] == Peak{.25, .25, .25});
  auto extra = peaksByCount(data, 2, 8);
  CHECK(extra[0].size() == 8 && extra[1][5] == Peak{});
  CHECK(peaksBySize({}, 2, 12).empty());
  CHECK(peaksBySize(data, 2, SIZE_MAX)[0].size() == 1);
  rejects([&] { peaksBySize(data, 3, 4); });
  rejects([&] { peaksByCount(data, 2, SIZE_MAX); });
  CHECK(volume(data, -2).front() == 1);
  CHECK(volume(data, 2)[1] == 1);
  CHECK(std::abs(volumeGain(-20) - .1) < 1e-6);
  rejects([] { volumeGain(INFINITY); });
  Audio sample{44100, 2, std::vector<float>(4411 * 2)};
  sample.samples[34] = .125f;
  sample.samples[233] = -.125f;
  for (auto rate : {32000u, 44100u, 48000u, 96000u, 8000u, 7350u}) {
    auto run = [&](size_t step) {
      Resampler r(44100, rate, 2, 1);
      std::vector<float> dst;
      auto feed = [&](auto result) {
        dst.insert(dst.end(), result.begin(), result.end());
      };
      std::span<const float> in = sample.samples;
      while (!in.empty()) {
        auto n = std::min(in.size(), step);
        feed(r.push(in.first(n)));
        in = in.subspan(n);
      }
      feed(r.finish());
      CHECK(r.finish().empty());
      rejects([&] { r.push({}); });
      return dst;
    };
    auto full = run(100000);
    CHECK(full == run(2));
    CHECK(full == run(3120));
    CHECK(full.size() == (4411 * rate + 44099) / 44100);
    CHECK(resample(sample, rate).frames() ==
          size_t(std::round(4411. * rate / 44100.)));
  }
  rejects([&] { resample(sample, 48000, 10); });
  rejects([&] { Resampler(0, 48000, 2, 2); });
  auto mono = remix(sample, 1);
  CHECK(mono.samples[17] == .0625f);
  CHECK(remix(mono, 2).samples[35] == mono.samples[17]);
}
