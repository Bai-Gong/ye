#pragma once
#include "bitstream.hpp"
#include <atomic>
#include <cmath>
#include <limits>
#include <ye/device.hpp>

namespace ye::detail {
class DeviceQueue {
  std::vector<float> ring;
  std::atomic<uint64_t> head = 0, tail = 0, processed = 0;
  std::atomic<float> level = 0;
  size_t cursor = 0;
  Audio source{};
  bool repeat = false;
  uint64_t streamingFrames = 0;

public:
  std::atomic_bool error = false, stopped = false;
  bool input = false;
  uint32_t rate = 0;
  uint16_t channels = 0;
  void playback(Audio data, bool loop) {
    expect(data.frames() && data.rate >= 7350 && data.rate <= 384000 &&
               data.channels <= 2,
           "invalid playback format");
    expect(std::all_of(data.samples.begin(), data.samples.end(),
                       [](float v) { return std::isfinite(v); }),
           "invalid playback sample");
    rate = data.rate;
    channels = data.channels;
    source = std::move(data);
    repeat = loop;
  }
  void beginStream(const Audio &first, uint64_t frames) {
    auto length = first.frames();
    expect(length && first.rate >= 7350 && first.rate <= 384000 &&
               first.channels <= 2 && length <= frames &&
               frames <= UINT64_MAX / first.channels &&
               length <= uint64_t(first.rate) * 2,
           "invalid streaming audio");
    rate = first.rate;
    channels = first.channels;
    streamingFrames = frames;
    ring.resize(size_t(rate) * channels * 2);
    append(first.samples);
  }
  size_t writableFrames() const noexcept {
    if (!streamingFrames || error || stopped)
      return 0;
    auto produced = head.load(std::memory_order_relaxed);
    auto pending = produced - tail.load(std::memory_order_acquire);
    return size_t(std::min<uint64_t>(streamingFrames - produced / channels,
                                     (ring.size() - pending) / channels));
  }
  void append(std::span<const float> samples) {
    expect(streamingFrames && !samples.empty() &&
               samples.size() % channels == 0 &&
               samples.size() / channels <= writableFrames(),
           "invalid streaming block");
    expect(std::all_of(samples.begin(), samples.end(),
                       [](float v) { return std::isfinite(v); }),
           "invalid streaming sample");
    auto pos = head.load(std::memory_order_relaxed);
    auto first = size_t(pos % ring.size());
    auto n = std::min(samples.size(), ring.size() - first);
    std::copy_n(samples.data(), n, ring.data() + first);
    std::copy_n(samples.data() + n, samples.size() - n, ring.data());
    head.store(pos + samples.size(), std::memory_order_release);
  }
  void capture(uint32_t hz, uint16_t count) {
    expect(hz >= 7350 && hz <= 384000 && count && count <= 32,
           "invalid capture format");
    input = true;
    rate = hz;
    channels = count;
    ring.resize(size_t(hz) * count * 3);
  }
  size_t pull(std::span<float> dest) noexcept {
    if (streamingFrames && !stopped && !error) {
      auto pos = tail.load(std::memory_order_relaxed);
      auto count =
          std::min<size_t>(dest.size() / channels * channels,
                           size_t(head.load(std::memory_order_acquire) - pos));
      if (!count) {
        if (dest.size() >= channels && pos / channels < streamingFrames)
          error = true;
        return 0;
      }
      auto first = size_t(pos % ring.size());
      auto n = std::min(count, ring.size() - first);
      std::copy_n(ring.data() + first, n, dest.data());
      std::copy_n(ring.data(), count - n, dest.data() + n);
      tail.store(pos + count, std::memory_order_release);
      return count;
    }
    size_t n = 0;
    if (!source.samples.empty() && !input && !stopped) {
      auto count = dest.size() / channels * channels;
      while (n < count) {
        auto take = std::min(count - n, source.samples.size() - cursor);
        if (!take)
          break;
        std::copy_n(source.samples.data() + cursor, take, dest.data() + n);
        cursor += take;
        n += take;
        if (cursor == source.samples.size() && repeat)
          cursor = 0;
      }
    }
    return n;
  }
  void consumed(std::span<const float> src) noexcept {
    float p = 0;
    for (auto x : src)
      p = std::max(p, std::abs(x));
    level.store(p, std::memory_order_relaxed);
    processed.fetch_add(src.size() / channels, std::memory_order_relaxed);
  }
  void push(std::span<const float> samples) noexcept {
    if (stopped || error || !input)
      return;
    auto offset = head.load(std::memory_order_relaxed);
    if (samples.size() % channels ||
        samples.size() >
            ring.size() - (offset - tail.load(std::memory_order_acquire))) {
      error = true;
      return;
    }
    for (float v : samples) {
      if (!std::isfinite(v)) {
        error = true;
        return;
      }
      ring[offset++ % ring.size()] = v;
    }
    head.store(offset, std::memory_order_release);
    consumed(samples);
  }
  Audio drain() {
    expect(input, "capture not active");
    auto read = tail.load(std::memory_order_relaxed);
    auto end = head.load(std::memory_order_acquire);
    Audio a{rate, channels, {}};
    a.samples.reserve(size_t(end - read));
    while (read != end)
      a.samples.push_back(ring[read++ % ring.size()]);
    tail.store(read, std::memory_order_release);
    return a;
  }
  float peak() const noexcept { return level.load(std::memory_order_relaxed); }
  uint64_t frames() const noexcept {
    return processed.load(std::memory_order_relaxed);
  }
  bool active() const noexcept {
    return !stopped && !error &&
           (input || repeat ||
            (streamingFrames && frames() < streamingFrames) ||
            (channels && frames() < source.samples.size() / channels));
  }
};
} // namespace ye::detail
