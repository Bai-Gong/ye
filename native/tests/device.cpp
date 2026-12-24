#include "../src/device_queue.hpp"
#include "check.hpp"
#include <array>
#include <thread>
using namespace ye;
using namespace ye::detail;
int main() {
  PcmDevice idle;
  CHECK(!idle.active() && !idle.failed() && !idle.recording());
  rejects([&] { idle.play({48000, 1, {}}); });
  rejects([&] { idle.play({48000, 1, {NAN}}); });
  rejects([&] { idle.drain(); });
  idle.stop();
  idle.stop();
  DeviceQueue once;
  once.playback({48000, 2, {.25f, .5f, -.25f, -.5f}}, false);
  std::array<float, 10> pcm{};
  CHECK(once.pull(pcm) == 4 && once.pull(pcm) == 0);
  CHECK(once.active() && once.frames() == 0);
  once.consumed({pcm.data(), 4});
  CHECK(once.frames() == 2 && !once.active() && once.peak() == .5f);
  DeviceQueue repeating;
  repeating.playback({44100, 2, {0, .5f, 0, -.5f}}, true);
  for (size_t i = 0; i < 500; i++) {
    CHECK(repeating.pull(pcm) == pcm.size());
    CHECK(pcm[1] == (i % 2 ? -.5f : .5f) && pcm[3] == -pcm[1]);
    repeating.consumed(pcm);
  }
  CHECK(repeating.frames() == 2500 && repeating.active());
  repeating.stopped = true;
  CHECK(!repeating.active() && !repeating.pull(pcm));
  DeviceQueue capture;
  capture.capture(8000, 2);
  std::array<float, 160> input{};
  for (unsigned i = 0; i < 160; i++)
    input[i] = float(i);
  // 10 minutes of 10 ms input, with a slower reader on a separate thread.
  constexpr unsigned n = 60000;
  std::atomic<unsigned> count = 0;
  std::thread producer([&] {
    for (unsigned i = 0; i < n && !capture.error; i++) {
      while (i > count.load() + 150)
        std::this_thread::yield();
      capture.push(input);
    }
  });
  while (count.load() < n && !capture.error) {
    auto block = capture.drain();
    CHECK(block.rate == 8000 && block.channels == 2);
    for (size_t i = 0; i < block.samples.size(); i++)
      CHECK(block.samples[i] == input[i % input.size()]);
    count += unsigned(block.samples.size() / input.size());
    if (block.samples.empty())
      std::this_thread::yield();
  }
  producer.join();
  CHECK(!capture.error && capture.frames() == size_t(n) * 80);
  for (int i = 0; i < 301; i++)
    capture.push(input);
  CHECK(capture.error && !capture.active() &&
        capture.drain().frames() == 24000);
  DeviceQueue invalid;
  invalid.capture(48000, 1);
  invalid.push(std::array<float, 2>{1, NAN});
  CHECK(invalid.error && invalid.drain().samples.empty());
  CHECK(!idle.writableFrames());
  rejects([&] { idle.append(input); });
  rejects([&] { idle.beginStream({48000, 2, {0, 0}}, 0); });
  DeviceQueue stream;
  stream.beginStream({8000, 2, {0, 1}}, uint64_t(n) * 80 + 1);
  CHECK(stream.writableFrames() == 15999);
  rejects([&] { stream.append(std::array<float, 2>{0, NAN}); });
  rejects([&] { stream.append(std::array<float, 1>{0}); });
  std::atomic<unsigned> sent = 0;
  std::thread writer([&] {
    for (unsigned i = 0; i < n; i++) {
      while (stream.writableFrames() < 80)
        std::this_thread::yield();
      auto block = input;
      block[0] = float(i);
      stream.append(block);
      sent.fetch_add(1);
    }
  });
  std::array<float, 2> seed{};
  CHECK(stream.pull(seed) == 2 && seed[0] == 0 && seed[1] == 1);
  stream.consumed(seed);
  for (unsigned i = 0; i < n; i++) {
    while (sent.load() <= i)
      std::this_thread::yield();
    std::array<float, 160> out{};
    CHECK(stream.pull(out) == out.size());
    CHECK(out[0] == float(i) && out[159] == 159);
    stream.consumed(out);
  }
  writer.join();
  CHECK(!stream.pull(seed) && !stream.error && !stream.active() &&
        stream.writableFrames() == 0);
  CHECK(stream.frames() == size_t(n) * 80 + 1);
  DeviceQueue underflow;
  underflow.beginStream({48000, 1, {0}}, 10);
  CHECK(underflow.pull(seed) == 1);
  CHECK(underflow.pull(seed) == 0 && underflow.error && !underflow.active());
}
