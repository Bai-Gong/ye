#pragma once
#include "audio.hpp"
namespace ye {
struct FlacInfo {
  uint32_t rate;
  uint16_t channels;
  unsigned depth;
  uint64_t totalFrames;
  std::size_t dataOffset;
};
FlacInfo inspectFlac(ByteView input);
Audio decodeFlac(ByteView input, std::size_t maxSamples = 128 * 1024 * 1024);
Bytes encodeFlac(const Audio &, unsigned depth = 24);
} // namespace ye
