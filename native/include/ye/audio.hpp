#pragma once
#include <cstdint>
#include <span>
#include <vector>
namespace ye {
using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;
enum class Pcm { U8, S16, S24, S32, F32 };
unsigned bits(Pcm);
struct Audio {
  std::uint32_t rate;
  std::uint16_t channels;
  std::vector<float> samples; // interleaved
  std::size_t frames() const;
  void reverse(std::size_t begin, std::size_t end);
};
struct WaveInfo {
  std::uint32_t rate;
  std::uint16_t channels;
  Pcm format;
  std::size_t offset, length;
  std::size_t frames() const;
};
WaveInfo inspectWave(ByteView data);
Audio decodeWave(ByteView data, std::size_t maxSamples = 128 * 1024 * 1024);
Bytes encodeWave(const Audio &, Pcm format = Pcm::S16);
std::vector<float> decodePcm(ByteView data, Pcm format);
Bytes encodePcm(std::span<const float> samples, Pcm format);
} // namespace ye
