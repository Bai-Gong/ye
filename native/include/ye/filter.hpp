#pragma once
#include "audio.hpp"
#include <array>
#include <deque>
namespace ye {
struct Peak {
  float min{}, max{}, rms{};
  bool operator==(const Peak &) const = default;
};
using Peaks = std::vector<std::vector<Peak>>; // channel, then bucket
Peaks peaksByCount(std::span<const float> input, unsigned channels,
                   std::size_t count);
Peaks peaksBySize(std::span<const float> input, unsigned channels,
                  std::size_t width);
float volumeGain(float db);
std::vector<float> volume(std::span<const float> input, float gain);
class Resampler {
  using Stereo = std::array<float, 2>;
  std::deque<Stereo> queue;
  std::uint32_t inRate, outRate, phase = 0;
  unsigned inCh, outCh;
  std::int64_t center = 0, base = 0, received = 0;
  bool finished = false;
  std::vector<std::array<double, 32>> weights;
  std::array<double, 32> kernel(std::uint32_t frac) const;
  void drain(std::vector<float> &out);

public:
  Resampler(std::uint32_t inputRate, std::uint32_t outputRate,
            unsigned inputChannels, unsigned outputChannels);
  std::vector<float> push(std::span<const float> samples);
  std::vector<float> finish();
};
// Full-file conversion preserves Yue's centered, normalized boundary kernels.
Audio resample(const Audio &source, std::uint32_t sampleRate,
               std::size_t maxSamples = 128 * 1024 * 1024);
Audio remix(const Audio &source, std::uint16_t channels);
} // namespace ye
