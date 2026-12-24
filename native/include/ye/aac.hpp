#pragma once
#include "audio.hpp"
#include <array>
namespace ye {
// AAC-LC with one 1024-sample raw data block per access unit.
struct AacConfig {
  uint32_t rate;
  uint16_t channels;
  bool operator==(const AacConfig &) const = default;
  Bytes asc() const;
  Bytes esds(uint32_t averageBitrate = 0, uint16_t id = 1) const;
  static AacConfig parseAsc(ByteView);
  Bytes adts(ByteView payload) const;
};
struct AacInfo {
  AacConfig config;
  size_t packets;
};
class AacDecoder {
  AacConfig config_;
  std::array<std::array<double, 1024>, 2> tail_{};
  std::array<bool, 2> previous_{};
  uint32_t noise_ = 0x6d2b79f5;

public:
  explicit AacDecoder(AacConfig config);
  Audio decode(ByteView raw);
};
class AacEncoder {
  AacConfig config_;
  unsigned kbps_;
  uint64_t remainder_ = 0;
  std::array<std::array<double, 1024>, 2> previous_{};

public:
  static constexpr unsigned delay = 1024;
  explicit AacEncoder(AacConfig config, unsigned kbps = 128);
  // Supply 1024 interleaved frames per call, except the final partial frame.
  // A last empty input drains overlap. The result excludes the ADTS header.
  Bytes encode(std::span<const float> interleaved);
};
AacInfo inspectAac(ByteView file);
Audio decodeAac(ByteView file, size_t maxSamples = 128 * 1024 * 1024);
Bytes encodeAac(const Audio &input, unsigned kbps = 128);
} // namespace ye
