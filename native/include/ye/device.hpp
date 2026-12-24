#pragma once
#include "audio.hpp"
#include <memory>
namespace ye {
// The owner calls all methods from one control thread. Device callbacks only
// consume immutable samples or enqueue input in a preallocated ring.
class PcmDevice {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  PcmDevice();
  ~PcmDevice();
  PcmDevice(const PcmDevice &) = delete;
  PcmDevice &operator=(const PcmDevice &) = delete;
  void play(Audio pcm, bool loop = false);
  // Stream a long timeline through a two-second queue. The first block
  // seeds the device and counts towards totalFrames. Continue feeding from
  // the same control thread while there is room. Underrun sets failed().
  void beginStream(Audio first, uint64_t totalFrames);
  size_t writableFrames() const noexcept;
  void append(std::span<const float> interleaved);
  // Request OS microphone permission in the application before calling
  // record().
  void record();
  void stop() noexcept;
  bool active() const noexcept;
  bool recording() const noexcept;
  bool failed() const noexcept;
  uint64_t frames() const noexcept; // processed frames, cumulative over loops
  float peak() const noexcept;
  uint32_t rate() const noexcept;
  uint16_t channels() const noexcept;
  // Drain at least once a second. Errors leave already delivered audio intact.
  Audio drain();
};
} // namespace ye
