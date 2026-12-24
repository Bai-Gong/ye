#pragma once
#include <deque>
#include <unordered_map>
#include <ye/timeline.hpp>
namespace ye::detail {
using StereoSample = std::array<double, 2>;
class MixCursor {
  AudioReader reader;
  uint32_t rate;
  int64_t offset, firstFrame, afterLast;
  int64_t start = -1;
  Audio cache{};
  std::unordered_map<int64_t, std::array<double, 32>> kernels;
  const float *at(int64_t n, const Job &job);
  std::array<double, 32> kernel(int64_t phase) const;
  StereoSample sample(int64_t frame, const Job &job);

public:
  explicit MixCursor(const TimelineClip &clip);
  void mix(const TimelineClip &, int64_t start, std::span<StereoSample> out,
           const Job &job);
};
} // namespace ye::detail
